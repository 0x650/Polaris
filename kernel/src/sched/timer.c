#include <asm/asm.h>
#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sched/timer.h>
#include <sys/prcb.h>

uint64_t time_at_boot = 0;

void timer_process_queue(void) {
	uint64_t now = timer_get_ns();
	struct prcb *this_processor = prcb_query_current_processor();
	LLIST_FOR_EACH_SAFE(this_processor->timer_queue, current, next) {
		struct timer *t = CONTAINER_OF(current, struct timer, p_links);

		if (__atomic_load_n(&t->expiry, __ATOMIC_ACQUIRE) == UINT64_MAX) {
			llist_node_delete(&this_processor->timer_queue, current);
			kfree(t, 'RMIT');
			continue;
		}

		if (t->expiry > now) {
			continue;
		}

		if (t->is_callback) {
			t->callback(t, t->ctx);
		} else {
			t->sleeping_thread->state = THREAD_READY;
			sched_enqueue_thread(t->sleeping_thread);
		}

		llist_node_delete(&this_processor->timer_queue, current);
		kfree(t, 'RMIT');
	}
}

int timer_register_callback(struct timespec *expiry_time,
							void (*callback)(struct timer *, void *ctx),
							void *ctx, struct timer **out_timer) {
	if (expiry_time->tv_nsec >= ONE_SECOND_IN_NS) {
		return -EINVAL;
	}

	if (expiry_time->tv_nsec < 0 || expiry_time->tv_sec < 0) {
		return -EINVAL;
	}

	if (expiry_time->tv_nsec == 0 && expiry_time->tv_sec == 0) {
		return -EINVAL;
	}

	struct timer *t = kmalloc(sizeof(struct timer), 'RMIT');

	if (t == NULL) {
		return -ENOMEM;
	}

	memzero(t, sizeof(struct timer));

	t->expiry = timer_timespec_to_time(expiry_time) + timer_get_ns();
	t->is_callback = true;
	t->callback = callback;
	t->ctx = ctx;

	bool saved = int_toggle(false);

	struct prcb *this_processor = prcb_query_current_processor();

	llist_push_back(&this_processor->timer_queue, &t->p_links);

	int_toggle(saved);

	if (out_timer != NULL) {
		*out_timer = t;
	}

	return 0;
}

int timer_sleep(struct timespec *expiry_time) {
	if (expiry_time->tv_nsec >= ONE_SECOND_IN_NS) {
		return -EINVAL;
	}

	if (expiry_time->tv_nsec < 0 || expiry_time->tv_sec < 0) {
		return -EINVAL;
	}

	if (expiry_time->tv_nsec == 0 && expiry_time->tv_sec == 0) {
		return -EINVAL;
	}

	struct timer *t = kmalloc(sizeof(struct timer), 'RMIT');

	if (t == NULL) {
		return -ENOMEM;
	}

	memzero(t, sizeof(struct timer));

	t->expiry = timer_timespec_to_time(expiry_time) + timer_get_ns();
	t->is_callback = false;

	bool saved = int_toggle(false);

	struct prcb *this_processor = prcb_query_current_processor();

	llist_push_back(&this_processor->timer_queue, &t->p_links);

	t->sleeping_thread = sched_get_running_thread();
	t->sleeping_thread->state = THREAD_SLEEPING;

	int_toggle(saved);

	sched_yield();

	return 0;
}

void timer_cancel(struct timer *t) {
	if (t == NULL) {
		return;
	}
	__atomic_store_n(&t->expiry, UINT64_MAX, __ATOMIC_SEQ_CST);
}

int syscall_sleep(void *ctx, struct timespec *request,
				  struct timespec *remaining) {
	(void)ctx;

	struct thread *running_thrd = sched_get_running_thread();
	struct process *running_proc = running_thrd->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, request,
							   sizeof(struct timespec))) {
		return -EFAULT;
	}

	if (remaining != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, remaining,
								   sizeof(struct timespec))) {
			return -EFAULT;
		}
	}

	uint64_t expiry = timer_timespec_to_time(request) + timer_get_ns();

	int ret = timer_sleep(request);

	uint64_t delta = timer_get_ns() - expiry;

	if (remaining != NULL) {
		timer_time_to_timespec(delta, remaining);
	}

	return ret;
}

int syscall_get_time(void *ctx, int clock, struct timespec *ts) {
	(void)ctx;

	struct thread *running_thrd = sched_get_running_thread();
	struct process *running_proc = running_thrd->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, ts,
							   sizeof(struct timespec))) {
		return -EFAULT;
	}

	switch (clock) {
		case CLOCK_REALTIME:
		case CLOCK_REALTIME_COARSE:
			timer_time_to_timespec(
				time_at_boot * ONE_SECOND_IN_NS + timer_get_ns(), ts);
			break;
		case CLOCK_BOOTTIME:
		case CLOCK_MONOTONIC:
		case CLOCK_MONOTONIC_RAW:
		case CLOCK_MONOTONIC_COARSE:
			timer_time_to_timespec(timer_get_ns(), ts);
			break;
		case CLOCK_PROCESS_CPUTIME_ID:
		case CLOCK_THREAD_CPUTIME_ID:
			timer_time_to_timespec(0, ts);
			break;
		default:
			return -EINVAL;
	}

	return 0;
}
