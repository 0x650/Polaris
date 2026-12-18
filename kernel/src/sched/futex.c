#include <errno.h>
#include <mm/virt.h>
#include <sched/futex.h>
#include <sched/process.h>
#include <sched/timer.h>

#define FUTEX_COUNT 256

struct futex_entry futexes[FUTEX_COUNT] = {0};
struct mutex futex_mutex = {0};

static struct futex_entry *
futex_get_entry_for_address_and_space(void *addr,
									  struct address_space *addr_space) {

	size_t t = ((uintptr_t)addr_space >> 4) ^ ((uintptr_t)addr >> 2);
	t *= 0x9E3779B97F4A7C15;
	struct futex_entry *entry = &futexes[t % FUTEX_COUNT];

	return entry;
}

struct futex_timeout_ctx {
	bool *timed_out;
	struct thread *waiter;
	struct futex_entry *entry;
};

static void futex_timeout(struct timer *t, void *ctx) {
	(void)t;

	struct futex_timeout_ctx *ftc = ctx;

	*(ftc->timed_out) = true;

	struct futex_entry *entry = ftc->entry;

	sched_wake_up_thread_in_wait_queue(&entry->waiters, ftc->waiter);
}

int syscall_futex_wait(void *ctx, int *addr, int val,
					   struct timespec *timeout) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	int ret = 0;

	if (!virt_validate_pointer(running_proc->addr_space, addr, sizeof(int))) {
		return -EFAULT;
	}

	mutex_acquire(&futex_mutex);

	if (*addr != val) {
		mutex_release(&futex_mutex);
		return -EAGAIN;
	}

	struct futex_entry *entry =
		futex_get_entry_for_address_and_space(addr, running_proc->addr_space);

	mutex_release(&futex_mutex);

	bool timed_out = false;

	struct futex_timeout_ctx ftc = {0};
	ftc.entry = entry;
	ftc.waiter = running_thread;
	ftc.timed_out = &timed_out;

	struct timer *t = NULL;

	if (timeout != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, timeout,
								   sizeof(struct timespec))) {
			return -EFAULT;
		}

		if ((ret = timer_register_callback(timeout, futex_timeout, &ftc, &t)) <
			0) {
			return ret;
		}
	}

	sched_push_running_thread_to_wait_queue(&entry->waiters);

	if (!timed_out && timeout != NULL) {
		timer_cancel(t);
	}

	ret = timed_out ? -ETIMEDOUT : 0;

	return ret;
}

int syscall_futex_wake(void *ctx, void *addr) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, addr, sizeof(int))) {
		return -EFAULT;
	}

	mutex_acquire(&futex_mutex);

	struct futex_entry *entry =
		futex_get_entry_for_address_and_space(addr, running_proc->addr_space);

	mutex_release(&futex_mutex);

	sched_wake_up_wait_queue(&entry->waiters);

	return 0;
}
