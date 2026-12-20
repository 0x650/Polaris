#include <dev/tty/pty.h>
#include <errno.h>
#include <klibc/mem.h>
#include <klibc/misc.h>
#include <klibc/ringbuffer.h>
#include <locks/mutex.h>
#include <mm/alloc.h>
#include <sched/event.h>
#include <termios.h>
#include <vfs/devtmpfs.h>
#include <vfs/poll.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

#define RINGBUFFER_BUFFER_SIZE 8192

struct pty_master;
struct pty_slave;

struct pty {
	struct mutex lock;
	size_t ref_count;

	size_t pty_name;
	struct termios term;
	struct winsize winsz;

	struct pty_master *master;
	struct pty_slave *slave;

	// slave writes -> master reads
	struct ringbuffer master_rb;
	struct event master_write_event;
	struct event master_read_event;

	// master writes -> slave reads
	struct ringbuffer slave_rb;
	struct event slave_write_event;
	struct event slave_read_event;

	struct poll_event master_p_event;
	struct poll_event slave_p_event;

	bool master_closed;
	bool slave_opened;
	bool slave_registered;
	size_t slave_count;
};

struct pty_master {
	struct resource res;
	struct pty *pty;
};

struct pty_slave {
	struct resource res;
	struct pty *pty;
};

static size_t pty_current_counter = 0;

static struct vfs_node *pts_node = NULL;
static struct resource *ptmx_resource = NULL;

static void pty_destroy(struct pty *p) {
	if (p->master_rb.buffer != NULL) {
		kfree(p->master_rb.buffer, 'MBRP');
	}
	if (p->slave_rb.buffer != NULL) {
		kfree(p->slave_rb.buffer, 'SBRP');
	}

	kfree(p, ' YTP');
}

static void pty_unref(struct pty *p) {
	if (__atomic_sub_fetch(&p->ref_count, 1, __ATOMIC_SEQ_CST) == 0) {
		pty_destroy(p);
	}
}

static void pty_ref(struct pty *p) {
	__atomic_add_fetch(&p->ref_count, 1, __ATOMIC_SEQ_CST);
}

static bool pty_slave_hung_up(struct pty *p) {
	return p->slave_opened && p->slave_count == 0;
}

static int pty_ioctl(struct pty *p, bool is_master, uint64_t request,
					 uintptr_t arg) {
	struct process *running_proc = sched_get_running_thread()->mother_proc;
	int ret = 0;
	bool flush_wake = false;

	mutex_acquire(&p->lock);

	switch (request) {
		case TCGETS: {
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct termios))) {
				ret = -EFAULT;
				break;
			}
			*(struct termios *)arg = p->term;
			break;
		}
		case TCSETS:
		case TCSETSW:
		case TCSETSF: {
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct termios))) {
				ret = -EFAULT;
				break;
			}
			p->term = *(struct termios *)arg;
			if (request == TCSETSF) {
				p->slave_rb.used = 0;
				p->slave_rb.read_ptr = 0;
				p->slave_rb.write_ptr = 0;
				flush_wake = true;
			}
			break;
		}
		case TIOCGWINSZ: {
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct winsize))) {
				ret = -EFAULT;
				break;
			}
			*(struct winsize *)arg = p->winsz;
			break;
		}
		case TIOCSWINSZ: {
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(struct winsize))) {
				ret = -EFAULT;
				break;
			}
			p->winsz = *(struct winsize *)arg;
			break;
		}
		case TIOCGPGRP:
		case TIOCSPGRP:
			break;
		case TIOCGSID: {
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(pid_t))) {
				ret = -EFAULT;
				break;
			}
			*(pid_t *)arg = running_proc->pid;
			break;
		}
		case TIOCGPTN: {
			if (!is_master) {
				ret = -ENOTTY;
				break;
			}
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(unsigned int))) {
				ret = -EFAULT;
				break;
			}
			*(unsigned int *)arg = (unsigned int)p->pty_name;
			break;
		}
		case TIOCSPTLCK: {
			if (!is_master) {
				ret = -ENOTTY;
			}
			break;
		}
		case TIOCSCTTY: {
			if (is_master) {
				ret = -ENOTTY;
			}
			break;
		}
		case FIONREAD: {
			if (!virt_validate_pointer(running_proc->addr_space, (void *)arg,
									   sizeof(int))) {
				ret = -EFAULT;
				break;
			}
			*(int *)arg =
				(int)(is_master ? p->master_rb.used : p->slave_rb.used);
			break;
		}
		default:
			ret = -ENOTTY;
			break;
	}

	mutex_release(&p->lock);

	if (flush_wake) {
		event_trigger(&p->slave_read_event);
		poll_event_trigger(&p->master_p_event);
	}

	return ret;
}

static int pty_master_ioctl(struct resource *res,
							struct resource_handle *handle, uint64_t request,
							uintptr_t arg) {
	(void)handle;
	return pty_ioctl(((struct pty_master *)res)->pty, true, request, arg);
}

static ssize_t pty_master_read(struct resource *res,
							   struct resource_handle *res_handle, void *buffer,
							   size_t length, off_t offset) {
	(void)offset;
	(void)res_handle;

	struct pty *p = ((struct pty_master *)res)->pty;

	mutex_acquire(&p->lock);

	while (ringbuffer_is_empty(&p->master_rb)) {
		if (pty_slave_hung_up(p)) {
			mutex_release(&p->lock);
			return 0;
		}
		if ((res_handle->flags & O_NONBLOCK) != 0) {
			mutex_release(&p->lock);
			return -EAGAIN;
		}

		event_reset(&p->master_write_event);
		mutex_release(&p->lock);

		event_wait(&p->master_write_event);
		mutex_acquire(&p->lock);
	}

	size_t bytes_read = ringbuffer_read(&p->master_rb, buffer, length);

	mutex_release(&p->lock);

	if (bytes_read > 0) {
		event_trigger(&p->master_read_event);
		poll_event_trigger(&p->slave_p_event);
	}

	return (ssize_t)bytes_read;
}

static ssize_t pty_master_write(struct resource *res,
								struct resource_handle *res_handle,
								const void *buffer, size_t length,
								off_t offset) {
	(void)offset;
	(void)res_handle;

	struct pty *p = ((struct pty_master *)res)->pty;
	size_t total = 0;

	mutex_acquire(&p->lock);

	while (total < length) {
		if (pty_slave_hung_up(p)) {
			mutex_release(&p->lock);
			return total > 0 ? (ssize_t)total : -EIO;
		}

		size_t chunk = ringbuffer_write(&p->slave_rb, (uint8_t *)buffer + total,
										length - total);
		if (chunk > 0) {
			total += chunk;
			mutex_release(&p->lock);

			event_trigger(&p->slave_write_event);
			poll_event_trigger(&p->slave_p_event);

			if (total == length) {
				return (ssize_t)total;
			}
			mutex_acquire(&p->lock);
			continue;
		}

		if ((res_handle->flags & O_NONBLOCK) != 0) {
			mutex_release(&p->lock);
			return total > 0 ? (ssize_t)total : -EAGAIN;
		}

		event_reset(&p->slave_read_event);
		mutex_release(&p->lock);

		event_wait(&p->slave_read_event);
		mutex_acquire(&p->lock);
	}

	mutex_release(&p->lock);
	return (ssize_t)total;
}

static short pty_master_poll(struct resource *res, struct poll_table *table,
							 short events) {
	struct pty *p = ((struct pty_master *)res)->pty;
	poll_wait(table, &p->master_p_event);

	short revents = 0;

	mutex_acquire(&p->lock);
	if (!ringbuffer_is_empty(&p->master_rb)) {
		revents |= POLLIN;
	}
	if (pty_slave_hung_up(p)) {
		revents |= POLLHUP;
	} else if (!ringbuffer_is_full(&p->slave_rb)) {
		revents |= POLLOUT;
	}
	mutex_release(&p->lock);

	return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

static void pty_master_destroy(struct resource *res) {
	struct pty_master *m = (struct pty_master *)res;
	struct pty *p = m->pty;

	mutex_acquire(&p->lock);
	p->master_closed = true;
	bool registered = p->slave_registered;
	p->slave_registered = false;
	mutex_release(&p->lock);

	event_trigger(&p->slave_write_event);
	event_trigger(&p->master_read_event);
	poll_event_trigger(&p->slave_p_event);

	if (registered) {
		char buffer[21] = {0};
		ultoa(p->pty_name, buffer, 10);
		devtmpfs_remove_device(buffer, pts_node);
	}

	pty_unref(p);
}

static int pty_slave_ioctl(struct resource *res, struct resource_handle *handle,
						   uint64_t request, uintptr_t arg) {
	(void)handle;
	return pty_ioctl(((struct pty_slave *)res)->pty, false, request, arg);
}

static int pty_slave_open(struct vfs_node *node,
						  struct resource_handle *handle) {
	(void)node;
	struct pty *p = ((struct pty_slave *)handle->res)->pty;

	mutex_acquire(&p->lock);
	if (p->master_closed) {
		mutex_release(&p->lock);
		return -EIO;
	}
	p->slave_opened = true;
	p->slave_count++;
	mutex_release(&p->lock);

	handle->node = NULL;
	return 0;
}

static void pty_slave_clone(struct resource_handle *handle) {
	struct pty *p = ((struct pty_slave *)handle->res)->pty;

	mutex_acquire(&p->lock);
	p->slave_count++;
	mutex_release(&p->lock);
}

static int pty_slave_close(struct resource_handle *handle) {
	struct pty *p = ((struct pty_slave *)handle->res)->pty;

	mutex_acquire(&p->lock);
	bool last = (p->slave_count > 0) && (--p->slave_count == 0);
	mutex_release(&p->lock);

	if (last) {
		event_trigger(&p->master_write_event);
		event_trigger(&p->slave_read_event);
		poll_event_trigger(&p->master_p_event);
	}

	return 0;
}

static ssize_t pty_slave_read(struct resource *res,
							  struct resource_handle *res_handle, void *buffer,
							  size_t length, off_t offset) {
	(void)offset;
	struct pty *p = ((struct pty_slave *)res)->pty;

	mutex_acquire(&p->lock);

	while (ringbuffer_is_empty(&p->slave_rb)) {
		if (p->master_closed) {
			mutex_release(&p->lock);
			return 0;
		}
		if ((res_handle->flags & O_NONBLOCK) != 0) {
			mutex_release(&p->lock);
			return -EAGAIN;
		}

		event_reset(&p->slave_write_event);
		mutex_release(&p->lock);

		event_wait(&p->slave_write_event);
		mutex_acquire(&p->lock);
	}

	size_t bytes_read = ringbuffer_read(&p->slave_rb, buffer, length);

	mutex_release(&p->lock);

	if (bytes_read > 0) {
		event_trigger(&p->slave_read_event);
		poll_event_trigger(&p->master_p_event);
	}

	return (ssize_t)bytes_read;
}

static size_t pty_slave_process_and_write(struct ringbuffer *rb,
										  const uint8_t *src, size_t len) {
	size_t i = 0;

	while (i < len) {
		size_t avail = rb->length - rb->used;
		if (avail == 0) {
			break;
		}

		if (src[i] == '\n') {
			if (avail < 2) {
				break;
			}
			ringbuffer_write(rb, "\r\n", 2);
			i++;
			continue;
		}

		size_t length_till_next_new_line = 0;
		while (i + length_till_next_new_line < len &&
			   length_till_next_new_line < avail &&
			   src[i + length_till_next_new_line] != '\n') {
			length_till_next_new_line++;
		}

		size_t written =
			ringbuffer_write(rb, src + i, length_till_next_new_line);
		i += written;
		if (written < length_till_next_new_line) {
			break;
		}
	}

	return i;
}

static ssize_t pty_slave_write(struct resource *res,
							   struct resource_handle *res_handle,
							   const void *buffer, size_t length,
							   off_t offset) {
	(void)offset;
	(void)res_handle;

	struct pty *p = ((struct pty_slave *)res)->pty;
	size_t total = 0;

	mutex_acquire(&p->lock);

	while (total < length) {
		if (p->master_closed) {
			mutex_release(&p->lock);
			return total > 0 ? (ssize_t)total : -EIO;
		}

		size_t chunk =
			(p->term.c_oflag & (OPOST | ONLCR)) != 0
				? pty_slave_process_and_write(
					  &p->master_rb, (uint8_t *)buffer + total, length - total)
				: ringbuffer_write(&p->master_rb, (uint8_t *)buffer + total,
								   length - total);
		if (chunk > 0) {
			total += chunk;
			mutex_release(&p->lock);

			event_trigger(&p->master_write_event);
			poll_event_trigger(&p->master_p_event);

			if (total == length) {
				return (ssize_t)total;
			}
			mutex_acquire(&p->lock);
			continue;
		}

		if ((res_handle->flags & O_NONBLOCK) != 0) {
			mutex_release(&p->lock);
			return total > 0 ? (ssize_t)total : -EAGAIN;
		}

		event_reset(&p->master_read_event);
		mutex_release(&p->lock);

		event_wait(&p->master_read_event);
		mutex_acquire(&p->lock);
	}

	mutex_release(&p->lock);
	return (ssize_t)total;
}

static short pty_slave_poll(struct resource *res, struct poll_table *table,
							short events) {
	struct pty *p = ((struct pty_slave *)res)->pty;
	poll_wait(table, &p->slave_p_event);

	short revents = 0;

	mutex_acquire(&p->lock);
	if (!ringbuffer_is_empty(&p->slave_rb)) {
		revents |= POLLIN;
	}
	if (p->master_closed) {
		revents |= POLLHUP;
	} else if (!ringbuffer_is_full(&p->master_rb)) {
		revents |= POLLOUT;
	}
	mutex_release(&p->lock);

	return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

static void pty_slave_destroy(struct resource *res) {
	struct pty_slave *s = (struct pty_slave *)res;
	pty_unref(s->pty);
}

static int pty_new(struct pty **pty, struct pty_master **master,
				   struct pty_slave **slave) {
	if (pty == NULL || master == NULL || slave == NULL) {
		return -EFAULT;
	}

	struct pty *p = kmalloc(sizeof(struct pty), ' YTP');
	if (p == NULL) {
		return -ENOMEM;
	}

	memzero(p, sizeof(struct pty));

	p->master_rb.buffer = kmalloc(RINGBUFFER_BUFFER_SIZE, 'MBRP');
	p->master_rb.length = RINGBUFFER_BUFFER_SIZE;
	if (p->master_rb.buffer == NULL) {
		pty_destroy(p);
		return -ENOMEM;
	}

	p->slave_rb.buffer = kmalloc(RINGBUFFER_BUFFER_SIZE, 'SBRP');
	p->slave_rb.length = RINGBUFFER_BUFFER_SIZE;
	if (p->slave_rb.buffer == NULL) {
		pty_destroy(p);
		return -ENOMEM;
	}

	p->winsz.ws_row = 25;
	p->winsz.ws_col = 80;

	p->term.c_iflag = ICRNL | IXON;
	p->term.c_oflag = OPOST | ONLCR;
	p->term.c_cflag = CS8 | CREAD | CLOCAL;
	p->term.c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK;
	p->term.c_cc[VINTR] = CTRL('C');
	p->term.c_cc[VEOF] = CTRL('D');
	p->term.c_cc[VSUSP] = CTRL('Z');

	struct pty_master *m = resource_create(sizeof(struct pty_master), 'MYTP');
	if (m == NULL) {
		pty_destroy(p);
		return -ENOMEM;
	}

	m->pty = p;
	p->master = m;

	m->res.stat.st_mode = S_IFCHR | 0666;
	m->res.ops.read = pty_master_read;
	m->res.ops.write = pty_master_write;
	m->res.ops.poll = pty_master_poll;
	m->res.ops.destroy = pty_master_destroy;
	m->res.ops.ioctl = pty_master_ioctl;

	pty_ref(p);

	struct pty_slave *s = resource_create(sizeof(struct pty_slave), 'SYTP');
	if (s == NULL) {
		resource_unref((struct resource *)m);
		return -ENOMEM;
	}

	s->pty = p;
	p->slave = s;

	s->res.stat.st_mode = S_IFCHR | 0666;
	s->res.ops.open = pty_slave_open;
	s->res.ops.clone = pty_slave_clone;
	s->res.ops.close = pty_slave_close;
	s->res.ops.read = pty_slave_read;
	s->res.ops.write = pty_slave_write;
	s->res.ops.poll = pty_slave_poll;
	s->res.ops.destroy = pty_slave_destroy;
	s->res.ops.ioctl = pty_slave_ioctl;

	pty_ref(p);

	*pty = p;
	*master = m;
	*slave = s;

	return 0;
}

static int ptmx_open(struct vfs_node *node,
					 struct resource_handle *resource_handle) {
	(void)node;

	struct pty *p = NULL;
	struct pty_master *master = NULL;
	struct pty_slave *slave = NULL;

	struct resource *ptmx_res = resource_handle->res;

	int ret = pty_new(&p, &master, &slave);
	if (ret < 0) {
		return ret;
	}

	p->pty_name = __atomic_fetch_add(&pty_current_counter, 1, __ATOMIC_SEQ_CST);

	char buffer[21] = {0};
	ultoa(p->pty_name, buffer, 10);

	ret = devtmpfs_add_device((struct resource *)slave, buffer, pts_node);
	resource_unref((struct resource *)slave);

	if (ret < 0) {
		resource_unref((struct resource *)master);
		return ret;
	}

	p->slave_registered = true;

	resource_handle->res = (struct resource *)master;
	resource_handle->node = NULL;
	resource_unref(ptmx_res);

	return 0;
}

void pty_init(void) {
	pts_node = devtmpfs_create_dir("pts");
	if (pts_node == NULL) {
		return;
	}

	ptmx_resource = resource_create(sizeof(struct resource), 'XMTP');
	if (ptmx_resource == NULL) {
		return;
	}

	ptmx_resource->ops.open = ptmx_open;

	devtmpfs_add_device(ptmx_resource, "ptmx", NULL);

	resource_unref(ptmx_resource);
}
