#include <debug/debug.h>
#include <dev/fb.h>
#include <dev/tty/console.h>
#include <errno.h>
#include <mm/virt.h>
#include <sched/process.h>
#include <termios.h>
#include <vfs/devtmpfs.h>
#include <vfs/poll.h>
#include <vfs/resource.h>

struct console_device {
	struct resource res;
	struct termios term;
	size_t width, height;
	bool decckm;
};

static struct console_device *console = NULL;
static struct poll_event console_poll_event = {0};

static ssize_t console_read(struct resource *this,
							struct resource_handle *handle, void *buffer,
							size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)buffer;
	(void)length;
	(void)offset;

	return -ENOSYS;
}

static ssize_t console_write(struct resource *this,
							 struct resource_handle *handle, const void *buffer,
							 size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)offset;

	const uint8_t *b = buffer;
	for (size_t i = 0; i < length; i++) {
		if ((console->term.c_oflag & ONLCR) &&
			(console->term.c_oflag & OPOST) && (b[i] == '\n')) {
			fb_putchar('\r');
		}
		fb_putchar(b[i]);
	}

	return length;
}

static int console_ioctl(struct resource *this, struct resource_handle *handle,
						 uint64_t op, uintptr_t arg) {
	(void)handle;

	ssize_t ret = 0;
	struct process *running_proc = sched_get_running_thread()->mother_proc;
	mutex_acquire(&this->lock);
	switch (op) {
		case TCGETS: {
			struct termios *t = (void *)arg;
			if (!virt_validate_pointer(running_proc->addr_space, t,
									   sizeof(struct termios))) {
				return -EFAULT;
			}
			*t = console->term;
			break;
		}
		case TCSETS:
		case TCSETSW:
		case TCSETSF: {
			struct termios *t = (void *)arg;
			if (!virt_validate_pointer(running_proc->addr_space, t,
									   sizeof(struct termios))) {
				return -EFAULT;
			}
			console->term = *t;
			break;
		}
		case TIOCGWINSZ: {
			struct winsize *w = (void *)arg;
			if (!virt_validate_pointer(running_proc->addr_space, w,
									   sizeof(struct winsize))) {
				return -EFAULT;
			}
			w->ws_row = fb.rows;
			w->ws_col = fb.cols;
			w->ws_xpixel = fb.width;
			w->ws_ypixel = fb.height;
			break;
		}
		default:
			ret = -EINVAL;
			break;
	}
	mutex_release(&this->lock);
	return ret;
}

static short console_poll(struct resource *res, struct poll_table *table,
						  short events) {
	(void)res;
	poll_wait(table, &console_poll_event);

	short revents = 0;

	revents |= POLLOUT;

	return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

void console_init(void) {
	console = resource_create(sizeof(struct console_device), 'lsnC');

	if (console == NULL) {
		return;
	}

	console->res.ops.write = console_write;
	console->res.ops.read = console_read;
	console->res.ops.ioctl = console_ioctl;
	console->res.ops.poll = console_poll;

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

	devtmpfs_add_device((struct resource *)console, "console", NULL);
	resource_unref((struct resource *)console);

	fb_clear();
	print_to_fb = false;
}
