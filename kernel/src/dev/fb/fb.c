#include "flanterm/src/flanterm_backends/fb.h"
#include "flanterm/src/flanterm.h"
#include <debug/debug.h>
#include <dev/fb.h>
#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/virt.h>
#include <sched/process.h>
#include <vfs/devtmpfs.h>
#if defined(__polaris__)
// Very funny
#include <linux/fb.h>
#elif defined(__linux__)
#include <linux/fb.h>
#else
#error "Fix this"
#endif

struct framebuffer fb = {0};
struct flanterm_context *flanterm_ctx = NULL;

struct resource *framebuffer_device = NULL;

static struct fb_var_screeninfo framebuffer_var_info = {0};
static struct fb_fix_screeninfo framebuffer_fix_info = {0};

void fb_init(uint32_t *framebuffer, size_t width, size_t height, size_t pitch,
			 uint8_t red_mask_size, uint8_t red_mask_shift,
			 uint8_t green_mask_size, uint8_t green_mask_shift,
			 uint8_t blue_mask_size, uint8_t blue_mask_shift) {
	fb.framebuffer = framebuffer;
	fb.width = width;
	fb.height = height;
	fb.pitch = pitch;
	fb.red_mask_size = red_mask_size;
	fb.red_mask_shift = red_mask_shift;
	fb.green_mask_size = green_mask_size;
	fb.green_mask_shift = green_mask_shift;
	fb.blue_mask_size = blue_mask_size;
	fb.blue_mask_shift = blue_mask_shift;

	flanterm_ctx = flanterm_fb_init(
		NULL, NULL, framebuffer, width, height, pitch, red_mask_size,
		red_mask_shift, green_mask_size, green_mask_shift, blue_mask_size,
		blue_mask_shift, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0,
		0, 0, 0, 0, 0, true);

	fb.rows = fb.width / 8;
	fb.cols = fb.height / 16;

	framebuffer_fix_info.smem_len = fb.pitch * fb.height;
	framebuffer_fix_info.mmio_len = fb.pitch * fb.height;
	framebuffer_fix_info.line_length = fb.pitch;
	framebuffer_fix_info.type = FB_TYPE_PACKED_PIXELS;
	framebuffer_fix_info.visual = FB_VISUAL_TRUECOLOR;

	framebuffer_var_info.xres = fb.width;
	framebuffer_var_info.yres = fb.height;
	framebuffer_var_info.xres_virtual = fb.width;
	framebuffer_var_info.yres_virtual = fb.height;
	framebuffer_var_info.bits_per_pixel = (fb.pitch / fb.width) * 8;
	framebuffer_var_info.red = (struct fb_bitfield){.offset = fb.red_mask_shift,
													.length = fb.red_mask_size,
													.msb_right = 0};
	framebuffer_var_info.green =
		(struct fb_bitfield){.offset = fb.green_mask_shift,
							 .length = fb.green_mask_size,
							 .msb_right = 0};
	framebuffer_var_info.blue =
		(struct fb_bitfield){.offset = fb.blue_mask_shift,
							 .length = fb.blue_mask_size,
							 .msb_right = 0};
	framebuffer_var_info.activate = FB_ACTIVATE_NOW;
	framebuffer_var_info.vmode = FB_VMODE_NONINTERLACED;
	framebuffer_var_info.width = -1;
	framebuffer_var_info.height = -1;
}

void fb_clear(void) {
	memzero(fb.framebuffer, fb.height * fb.pitch);
	if (flanterm_ctx != NULL) {
		flanterm_write(flanterm_ctx, "\033c", 2);
	}
}

void fb_putchar(char c) {
	if (flanterm_ctx != NULL) {
		flanterm_write(flanterm_ctx, &c, 1);
	}
}

void fb_puts(const char *s) {
	if (flanterm_ctx != NULL) {
		flanterm_write(flanterm_ctx, s, strlen(s));
	}
}

void fb_write(const char *s, size_t len) {
	if (flanterm_ctx != NULL) {
		flanterm_write(flanterm_ctx, s, len);
	}
}

static ssize_t fbdev_write(struct resource *this,
						   struct resource_handle *handle, const void *buffer,
						   size_t length, off_t offset) {
	(void)handle;
	if (offset + length > fb.height * fb.pitch) {
		return -EINVAL;
	}

	mutex_acquire(&this->lock);

	memcpy(&fb.framebuffer[offset], buffer, length);

	mutex_release(&this->lock);

	return length;
}

static ssize_t fbdev_read(struct resource *this, struct resource_handle *handle,
						  void *buffer, size_t length, off_t offset) {
	(void)handle;
	if (offset + length > fb.height * fb.pitch) {
		return -EINVAL;
	}

	mutex_acquire(&this->lock);

	memcpy(buffer, &fb.framebuffer[offset], length);

	mutex_release(&this->lock);

	return length;
}

static struct page *fb_pages = NULL;

static struct page *fbdev_get_page(struct resource *this, int flags,
								   size_t page_idx) {
	(void)flags;
	mutex_acquire(&this->lock);
	if (fb_pages == NULL) {
		fb_pages = kmalloc(sizeof(struct page) *
							   ((fb.height * fb.pitch) >> PAGE_SHIFT),
						   'GPBF');
		if (fb_pages == NULL) {
			mutex_release(&this->lock);
			return NULL;
		}

		memzero(fb_pages,
				sizeof(struct page) * ((fb.height * fb.pitch) >> PAGE_SHIFT));
	}

	if (page_idx > ((fb.height * fb.pitch) >> PAGE_SHIFT)) {
		mutex_release(&this->lock);
		return NULL;
	}

	struct page *p = &fb_pages[page_idx];
	if (p->usage != PAGE_USAGE_FAKE) {
		p->usage = PAGE_USAGE_FAKE;
		p->page_frame_number =
			(((uintptr_t)fb.framebuffer - (uintptr_t)MEM_PHYS_OFFSET) >>
			 PAGE_SHIFT) +
			page_idx;
	}

	mutex_release(&this->lock);
	return p;
}

static int fbdev_ioctl(struct resource *this, struct resource_handle *handle,
					   uint64_t op, uintptr_t arg) {
	(void)handle;
	struct process *running_proc = sched_get_running_thread()->mother_proc;

	switch (op) {
		case FBIOGET_VSCREENINFO:
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct fb_var_screeninfo))) {
				return -EFAULT;
			}
			*(struct fb_var_screeninfo *)arg = framebuffer_var_info;
			return 0;
		case FBIOGET_FSCREENINFO:
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct fb_fix_screeninfo))) {
				return -EFAULT;
			}
			*(struct fb_fix_screeninfo *)arg = framebuffer_fix_info;
			return 0;
		case FBIOPUT_VSCREENINFO:
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct fb_var_screeninfo))) {
				return -EFAULT;
			}

			mutex_acquire(&this->lock);
			framebuffer_var_info = *(struct fb_var_screeninfo *)arg;
			mutex_release(&this->lock);
			return 0;
		case FBIOBLANK:
			return 0;
		default:
			return resource_stub_ioctl(this, handle, op, arg);
	}
}

void fbdev_init(void) {
	framebuffer_device = resource_create(sizeof(struct resource), 'VDBF');
	if (framebuffer_device == NULL) {
		return;
	}

	framebuffer_device->ops.read = fbdev_read;
	framebuffer_device->ops.write = fbdev_write;
	framebuffer_device->ops.ioctl = fbdev_ioctl;

	framebuffer_device->ops.get_page = fbdev_get_page;

	devtmpfs_add_device(framebuffer_device, "fbdev", NULL);
	resource_unref(framebuffer_device);

	int ret = vfs_symlink(NULL, NULL, "/dev/fbdev", "/dev/fb0");
	if (ret < 0) {
		kprintf("Failed to symlink /dev/fb0 to /dev/fbdev: %d\n", ret);
	}
}
