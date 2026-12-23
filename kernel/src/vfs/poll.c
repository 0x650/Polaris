#include <errno.h>
#include <klibc/mem.h>
#include <klibc/misc.h>
#include <mm/alloc.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sched/timer.h>
#include <vfs/poll.h>
#include <vfs/vfs.h>

void poll_wait(struct poll_table *table, struct poll_event *event) {
	if (table == NULL || event == NULL || table->ret < 0) {
		return;
	}

	struct poll_waiter *w = kmalloc(sizeof(struct poll_waiter), 'WLOP');
	if (w == NULL) {
		table->ret = -ENOMEM;
		return;
	}

	memzero(w, sizeof(struct poll_waiter));
	w->event = event;
	w->table = table;
	w->next = table->waiters;
	table->waiters = w;

	spinlock_acquire(&event->lock);
	llist_push_back(&event->waiters, &w->pe_link);
	spinlock_release(&event->lock);
}

void poll_event_trigger(struct poll_event *event) {
	llist_t to_wake = {0};

	spinlock_acquire(&event->lock);
	LLIST_FOR_EACH_SAFE(event->waiters, current, next) {
		struct poll_waiter *waiter =
			CONTAINER_OF(current, struct poll_waiter, pe_link);
		struct poll_table *table = waiter->table;
		struct thread *waiter_thread = NULL;

		spinlock_acquire(&table->lock);
		if (table->state == POLL_STATE_ARMING) {
			table->state = POLL_STATE_TRIGGERED;
		} else if (table->state == POLL_STATE_SLEEPING) {
			table->state = POLL_STATE_TRIGGERED;
			waiter_thread = table->thrd;
		}
		spinlock_release(&table->lock);

		if (waiter_thread != NULL) {
			llist_push_back(&to_wake, &waiter_thread->q_link);
		}
	}
	spinlock_release(&event->lock);

	LLIST_FOR_EACH_SAFE(to_wake, current, next) {
		struct thread *thrd = CONTAINER_OF(current, struct thread, q_link);
		llist_node_delete(&to_wake, &thrd->q_link);

		spinlock_acquire(&thrd->lock);

		if (thrd->state == THREAD_TERMINATED) {
			spinlock_release(&thrd->lock);
			thread_destroy(thrd);
			continue;
		}

		thrd->state = THREAD_READY;
		spinlock_release(&thrd->lock);

		sched_enqueue_thread(thrd);
	}
}

struct poll_timeout_ctx {
	struct poll_table *table;
	bool *timed_out;
};

static void poll_timer_callback(struct timer *timer, void *ctx) {
	(void)timer;

	struct poll_timeout_ctx *ptc = ctx;
	*(ptc->timed_out) = true;

	struct poll_table *table = ptc->table;
	struct thread *thrd = NULL;

	spinlock_acquire(&table->lock);
	if (table->state == POLL_STATE_ARMING) {
		table->state = POLL_STATE_TRIGGERED;
	} else if (table->state == POLL_STATE_SLEEPING) {
		table->state = POLL_STATE_TRIGGERED;
		thrd = table->thrd;
	}
	spinlock_release(&table->lock);

	if (thrd != NULL) {
		spinlock_acquire(&thrd->lock);

		if (thrd->state == THREAD_TERMINATED) {
			spinlock_release(&thrd->lock);
			thread_destroy(thrd);
			return;
		}

		thrd->state = THREAD_READY;
		spinlock_release(&thrd->lock);
		sched_enqueue_thread(thrd);
	}
}

int poll_table_wait(struct poll_table *table, struct timespec *timeout) {
	struct thread *running_thread = table->thrd;
	bool timed_out = false;

	int ret = 0;
	struct poll_timeout_ctx ctx = {0};
	ctx.table = table;
	ctx.timed_out = &timed_out;

	struct timer *t = NULL;

	if (timeout != NULL) {
		if ((ret = timer_register_callback(timeout, poll_timer_callback, &ctx,
										   &t)) < 0) {
			return ret;
		}
	}

	bool should_sleep = false;
	spinlock_acquire(&table->lock);
	if (table->state != POLL_STATE_TRIGGERED) {
		table->state = POLL_STATE_SLEEPING;
		running_thread->state = THREAD_WAITING;
		should_sleep = true;
	}
	spinlock_release(&table->lock);

	if (should_sleep) {
		sched_yield();
	}

	if (!timed_out && timeout != NULL) {
		timer_cancel(t);
	}

	ret = timed_out ? -ETIMEDOUT : 0;

	return ret;
}

static short poll_resource(struct resource *res, struct poll_table *table,
						   short events) {
	if (res->ops.poll == NULL) {
		return (POLLIN | POLLOUT) & events;
	}
	return res->ops.poll(res, table, events) &
		   (events | POLLERR | POLLHUP | POLLNVAL);
}

ssize_t syscall_ppoll(void *ctx, struct pollfd *fds, size_t nfds,
					  struct timespec *timeout, void *sigmask) {
	(void)ctx;
	(void)sigmask;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	ssize_t ret = 0;

	if (nfds > MAX_RESOURCE_HANDLES) {
		return -EINVAL;
	}

	if (timeout != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, timeout,
								   sizeof(struct timespec))) {
			return -EFAULT;
		}
	}

	if (nfds == 0) {
		if (timeout != NULL) {
			ret = timer_sleep(timeout);
		}
		return ret;
	}

	if (!virt_validate_pointer(running_proc->addr_space, fds,
							   sizeof(struct pollfd) * nfds)) {
		return -EFAULT;
	}

	struct resource **polled_resources =
		kmalloc(sizeof(struct resource *) * nfds, 'SROP');

	if (polled_resources == NULL) {
		return -ENOMEM;
	}

	struct poll_table table = {0};

	memzero(polled_resources, sizeof(struct resource *) * nfds);

	for (nfds_t i = 0; i < nfds; i++) {
		fds[i].revents = 0;
		if (fds[i].fd < 0) {
			continue;
		}
		struct resource_handle *handle =
			vfs_get_handle_for_fd(running_proc, fds[i].fd);
		if (handle != NULL && handle->res != NULL) {
			resource_ref(handle->res);
			polled_resources[i] = handle->res;
		}
	}

	table.thrd = running_thread;
	table.state = POLL_STATE_ARMING;

	size_t ready = 0;
	for (nfds_t i = 0; i < nfds; i++) {
		if (fds[i].fd < 0) {
			continue;
		}
		if (polled_resources[i] == NULL) {
			fds[i].revents = POLLNVAL;
			ready++;
			continue;
		}

		short rev = poll_resource(polled_resources[i], &table, fds[i].events);
		if (table.ret < 0) {
			ret = table.ret;
			goto out_cleanup;
		}
		if (rev != 0) {
			fds[i].revents = rev;
			ready++;
		}
	}

	uint64_t wakeup_time = UINT64_MAX;
	if (timeout != NULL) {
		uint64_t now = timer_get_ns();
		uint64_t dur = timer_timespec_to_time(timeout);
		wakeup_time = (UINT64_MAX - now < dur) ? UINT64_MAX : now + dur;
	}

	while (ready == 0) {
		struct timespec remaining_ts = {0};
		struct timespec *wait_timeout = NULL;

		if (wakeup_time != UINT64_MAX) {
			uint64_t now = timer_get_ns();
			if (now >= wakeup_time) {
				break;
			}
			uint64_t rem = wakeup_time - now;
			remaining_ts.tv_sec = rem / ONE_SECOND_IN_NS;
			remaining_ts.tv_nsec = rem % ONE_SECOND_IN_NS;
			wait_timeout = &remaining_ts;
		}

		int wait_ret = poll_table_wait(&table, wait_timeout);
		if (wait_ret == -ETIMEDOUT) {
			break;
		}
		if (wait_ret < 0) {
			ret = wait_ret;
			goto out_cleanup;
		}

		spinlock_acquire(&table.lock);
		table.state = POLL_STATE_ARMING;
		spinlock_release(&table.lock);

		for (nfds_t i = 0; i < nfds; i++) {
			if (fds[i].fd < 0 || polled_resources[i] == NULL) {
				continue;
			}
			short rev = poll_resource(polled_resources[i], NULL, fds[i].events);
			if (rev != 0) {
				fds[i].revents = rev;
				ready++;
			}
		}
	}

	ret = (ssize_t)ready;

out_cleanup:
	struct poll_waiter *w = table.waiters;
	while (w != NULL) {
		struct poll_waiter *next = w->next;

		spinlock_acquire(&w->event->lock);
		llist_node_delete(&w->event->waiters, &w->pe_link);
		spinlock_release(&w->event->lock);

		kfree(w, 'WLOP');
		w = next;
	}

	table.waiters = NULL;
	for (nfds_t i = 0; i < nfds; i++) {
		if (polled_resources[i] != NULL) {
			resource_unref(polled_resources[i]);
		}
	}

	kfree(polled_resources, 'SROP');
	return ret;
}
