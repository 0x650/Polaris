#include <asm/asm.h>
#include <debug/debug.h>
#include <locks/mutex.h>
#include <sched/sched.h>

extern bool sched_running;

bool mutex_try_acquire(struct mutex *mtx) {
	if (!int_state() && sched_running) {
		PANIC("Trying to acquire a mutex with preemption disabled");
	}

	uintptr_t expected = 0;
	return __atomic_compare_exchange_n(
		&mtx->owner, &expected, (uintptr_t)sched_get_running_thread(), false,
		__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

void mutex_acquire(struct mutex *mtx) {
	while (!mutex_try_acquire(mtx)) {
		sched_push_running_thread_to_wait_queue(&mtx->waiters);
	}
}

void mutex_release(struct mutex *mtx) {
	if (mtx->owner != (uintptr_t)sched_get_running_thread()) {
		PANIC("Releasing an unowned mutex");
	}

	__atomic_store_n(&mtx->owner, 0, __ATOMIC_RELEASE);
	sched_pop_thread_in_wait_queue(&mtx->waiters);
}
