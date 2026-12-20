#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <sched/event.h>
#include <stdatomic.h>

void event_trigger(struct event *ev) {
	__atomic_store_n(&ev->state, true, __ATOMIC_SEQ_CST);
	sched_wake_up_wait_queue(&ev->waiters);
}

void event_reset(struct event *ev) {
	__atomic_store_n(&ev->state, false, __ATOMIC_SEQ_CST);
}

void event_wait(struct event *ev) {
	if (__atomic_load_n(&ev->state, __ATOMIC_ACQUIRE)) {
		return;
	}
	sched_push_running_thread_to_wait_queue(&ev->waiters);
}

bool event_test(struct event *ev) {
	return __atomic_load_n(&ev->state, __ATOMIC_ACQUIRE);
}
