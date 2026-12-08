#include <asm/asm.h>
#include <locks/mutex.h>
#include <sched/sched.h>

bool mutex_try_acquire(struct mutex *mtx) {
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
	sched_pop_thread_in_wait_queue(&mtx->waiters);
	__atomic_store_n(&mtx->owner, 0, __ATOMIC_RELEASE);
}
