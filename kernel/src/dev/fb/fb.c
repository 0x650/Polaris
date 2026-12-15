#include "flanterm/src/flanterm_backends/fb.h"
#include "flanterm/src/flanterm.h"
#include <dev/fb.h>
#include <klibc/mem.h>

struct framebuffer fb = {0};
struct flanterm_context *flanterm_ctx = NULL;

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
