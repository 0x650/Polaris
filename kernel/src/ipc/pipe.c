#include <errno.h>
#include <ipc/pipe.h>
#include <klibc/ringbuffer.h>
#include <mm/alloc.h>
#include <mm/virt.h>
#include <vfs/poll.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

#include <debug/debug.h>

#define RINGBUFFER_BUFFER_SIZE 8192

struct pipe {
	struct resource res;
	struct ringbuffer rb;

	struct event write_event;
	struct event read_event;

	struct poll_event p_event;

	size_t writer_count;
	size_t reader_count;
};

static ssize_t pipe_read(struct resource *res,
						 struct resource_handle *res_handle, void *buffer,
						 size_t length, off_t offset) {
	(void)offset;
	if (length == 0) {
		return 0;
	}

	struct pipe *p = (struct pipe *)res;

	mutex_acquire(&res->lock);

	while (ringbuffer_is_empty(&p->rb)) {
		if (__atomic_load_n(&p->writer_count, __ATOMIC_ACQUIRE) == 0) {
			mutex_release(&res->lock);
			return 0;
		}
		if ((res_handle->flags & O_NONBLOCK) != 0) {
			mutex_release(&res->lock);
			return -EAGAIN;
		}

		event_reset(&p->write_event);
		mutex_release(&res->lock);

		event_wait(&p->write_event);
		mutex_acquire(&res->lock);
	}

	size_t bytes_read = ringbuffer_read(&p->rb, buffer, length);

	mutex_release(&res->lock);

	if (bytes_read > 0) {
		event_trigger(&p->read_event);
		poll_event_trigger(&p->p_event);
	}

	return (ssize_t)bytes_read;
}

static ssize_t pipe_write(struct resource *res,
						  struct resource_handle *res_handle,
						  const void *buffer, size_t length, off_t offset) {
	(void)offset;
	if (length == 0) {
		return 0;
	}

	struct pipe *p = (struct pipe *)res;
	size_t total = 0;

	mutex_acquire(&res->lock);

	while (total < length) {
		if (__atomic_load_n(&p->reader_count, __ATOMIC_ACQUIRE) == 0) {
			mutex_release(&res->lock);
			return total > 0 ? (ssize_t)total : -EPIPE;
		}

		size_t chunk = ringbuffer_write(&p->rb, (const uint8_t *)buffer + total,
										length - total);
		if (chunk > 0) {
			total += chunk;
			mutex_release(&res->lock);

			event_trigger(&p->write_event);
			poll_event_trigger(&p->p_event);

			if (total == length) {
				return (ssize_t)total;
			}
			mutex_acquire(&res->lock);
			continue;
		}

		if ((res_handle->flags & O_NONBLOCK) != 0) {
			mutex_release(&res->lock);
			return total > 0 ? (ssize_t)total : -EAGAIN;
		}

		event_reset(&p->read_event);
		mutex_release(&res->lock);

		event_wait(&p->read_event);
		mutex_acquire(&res->lock);
	}

	mutex_release(&res->lock);
	return (ssize_t)total;
}

static short pipe_poll(struct resource *res, struct poll_table *table,
					   short events) {
	struct pipe *p = (struct pipe *)res;
	poll_wait(table, &p->p_event);

	short revents = 0;

	mutex_acquire(&res->lock);
	if (!ringbuffer_is_empty(&p->rb)) {
		revents |= POLLIN;
	}
	if (__atomic_load_n(&p->writer_count, __ATOMIC_ACQUIRE) == 0) {
		revents |= POLLHUP;
	}
	if (__atomic_load_n(&p->reader_count, __ATOMIC_ACQUIRE) == 0) {
		revents |= POLLERR;
	} else if (!ringbuffer_is_full(&p->rb)) {
		revents |= POLLOUT;
	}
	mutex_release(&res->lock);

	return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

static void pipe_clone(struct resource_handle *handle) {
	struct pipe *p = (struct pipe *)handle->res;

	if ((handle->flags & O_RDONLY) != 0) {
		__atomic_add_fetch(&p->reader_count, 1, __ATOMIC_RELEASE);
	} else if ((handle->flags & O_WRONLY) != 0) {
		__atomic_add_fetch(&p->writer_count, 1, __ATOMIC_RELEASE);
	}
}

static int pipe_close(struct resource_handle *handle) {
	struct pipe *p = (struct pipe *)handle->res;

	if ((handle->flags & O_RDONLY) != 0) {
		if (__atomic_sub_fetch(&p->reader_count, 1, __ATOMIC_RELEASE) == 0) {
			event_trigger(&p->read_event);
			poll_event_trigger(&p->p_event);
		}
	} else if ((handle->flags & O_WRONLY) != 0) {
		if (__atomic_sub_fetch(&p->writer_count, 1, __ATOMIC_RELEASE) == 0) {
			event_trigger(&p->write_event);
			poll_event_trigger(&p->p_event);
		}
	}

	return 0;
}

static void pipe_destroy(struct resource *this) {
	struct pipe *p = (struct pipe *)this;
	kfree(p->rb.buffer, 'FBIP');
}

int syscall_pipe(void *ctx, int *fds, int flags) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, fds,
							   sizeof(int) * 2)) {
		return -EFAULT;
	}

	void *pipe_buffer = kmalloc(RINGBUFFER_BUFFER_SIZE, 'FBIP');
	if (pipe_buffer == NULL) {
		return -ENOMEM;
	}

	struct pipe *p = resource_create(sizeof(struct pipe), 'EPIP');
	if (p == NULL) {
		kfree(pipe_buffer, 'FBIP');
		return -ENOMEM;
	}

	p->res.ops.clone = pipe_clone;
	p->res.ops.read = pipe_read;
	p->res.ops.write = pipe_write;
	p->res.ops.poll = pipe_poll;
	p->res.ops.destroy = pipe_destroy;
	p->res.ops.close = pipe_close;
	p->res.stat.st_mode = S_IFIFO;

	p->rb.buffer = pipe_buffer;
	p->rb.length = RINGBUFFER_BUFFER_SIZE;

	p->writer_count++;
	p->reader_count++;

	struct resource_handle *handle_w =
		vfs_open_resource((struct resource *)p, flags | O_WRONLY);
	if (handle_w == NULL) {
		resource_unref((struct resource *)p);
		return -ENOMEM;
	}

	struct resource_handle *handle_r =
		vfs_open_resource((struct resource *)p, flags | O_RDONLY);
	if (handle_r == NULL) {
		vfs_close(handle_w);
		resource_unref((struct resource *)p);
		return -ENOMEM;
	}

	mutex_acquire(&running_proc->lock);

	int fd_r = vfs_get_fd_for_process(running_proc);
	if (fd_r < 0) {
		mutex_release(&running_proc->lock);
		vfs_close(handle_r);
		vfs_close(handle_w);
		resource_unref((struct resource *)p);

		return fd_r;
	}
	running_proc->res_handles[fd_r] = handle_r;

	int fd_w = vfs_get_fd_for_process(running_proc);
	if (fd_w < 0) {
		vfs_close(handle_r);
		vfs_close(handle_w);
		resource_unref((struct resource *)p);

		running_proc->res_handles[fd_r] = NULL;

		mutex_release(&running_proc->lock);
		return fd_w;
	}

	running_proc->res_handles[fd_w] = handle_w;
	mutex_release(&running_proc->lock);

	fds[0] = fd_r;
	fds[1] = fd_w;

	return 0;
}
