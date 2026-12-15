#include "fb/flanterm/src/flanterm.h"
#include <debug/debug.h>
#include <dev/fb.h>
#include <errno.h>
#include <termios.h>
#include <vfs/devtmpfs.h>
#include <vfs/resource.h>

struct console_device {
	struct resource res;
	struct termios term;
	size_t width, height;
	bool decckm;
};

static struct console_device *console = NULL;

static ssize_t console_read(struct resource *this, void *buffer, size_t length,
							off_t offset) {
	(void)this;
	(void)buffer;
	(void)length;
	(void)offset;

	return -ENOSYS;
}

static ssize_t console_write(struct resource *this, const void *buffer,
							 size_t length, off_t offset) {
	(void)this;
	(void)buffer;
	(void)length;
	(void)offset;

	fb_write(buffer, length);

	return length;
}

static int console_ioctl(struct resource *this, uint64_t op, uintptr_t arg) {
	ssize_t ret = 0;
	mutex_acquire(&this->lock);
	switch (op) {
		case TCGETS: {
			struct termios *t = (void *)arg;
			if (t)
				*t = console->term;
			break;
		}
		case TCSETS:
		case TCSETSW:
		case TCSETSF: {
			struct termios *t = (void *)arg;
			if (t)
				console->term = *t;
			break;
		}
		case TIOCGWINSZ: {
			struct winsize *w = (void *)arg;
			if (w) {
				w->ws_row = fb.rows;
				w->ws_col = fb.cols;
				w->ws_xpixel = fb.width;
				w->ws_ypixel = fb.height;
			} else {
				ret = -EINVAL;
			}
			break;
		}
		default:
			ret = -EINVAL;
			break;
	}
	mutex_release(&this->lock);
	return ret;
}

void console_init(void) {
	console = resource_create(sizeof(struct console_device), 'lsnC');

	if (console == NULL) {
		return;
	}

	console->res.ops.write = console_write;
	console->res.ops.read = console_read;
	console->res.ops.ioctl = console_ioctl;

	console->res.stat.st_size = 0;
	console->res.stat.st_blocks = 0;
	console->res.stat.st_blksize = 4096;
	console->res.stat.st_rdev = resource_create_dev_id();
	console->res.stat.st_mode = 0644 | S_IFCHR;

	console->term.c_iflag = BRKINT | IGNPAR | ICRNL | IXON | IMAXBEL;
	console->term.c_oflag = OPOST | ONLCR;
	console->term.c_cflag = CS8 | CREAD;
	console->term.c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK;
	console->term.c_cc[VINTR] = CTRL('C');
	console->term.c_cc[VEOF] = CTRL('D');
	console->term.c_cc[VSUSP] = CTRL('Z');

	devtmpfs_add_device((struct resource *)console, "console");
	resource_unref((struct resource *)console);

	fb_clear();
	print_to_fb = false;
}
