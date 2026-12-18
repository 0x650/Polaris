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

void event_reset_many(struct event_many *em) {
	spinlock_acquire(&em->lock);
	__atomic_store_n(&em->state, false, __ATOMIC_RELEASE);
	spinlock_release(&em->lock);
}

bool event_test_many(struct event_many *em) {
	return __atomic_load_n(&em->state, __ATOMIC_ACQUIRE);
}

int event_wait_on_many(struct event_many **em, size_t count) {
	if (count == 0) {
		return -EINVAL;
	}

	struct event_many_node *many_nodes =
		kmalloc(sizeof(struct event_many_node) * count, 'NMVE');
	if (many_nodes == NULL) {
		return -ENOMEM;
	}

	memzero(many_nodes, sizeof(struct event_many_node) * count);

	struct thread *running_thrd = sched_get_running_thread();
	struct event_many_coord coord = {0};
	coord.thrd = running_thrd;
	coord.state = EVENT_COORD_ARMING;
	coord.triggered_index = -1;

	size_t attached = 0;
	int index = -1;

	for (size_t i = 0; i < count; i++) {
		if (__atomic_load_n(&coord.state, __ATOMIC_ACQUIRE) ==
			EVENT_COORD_TRIGGERED) {
			break;
		}

		struct event_many_node *node = &many_nodes[i];
		struct event_many *ev = em[i];

		spinlock_acquire(&ev->lock);
		if (event_test_many(ev)) {
			index = (int)i;
			spinlock_release(&ev->lock);
			goto cleanup;
		}

		node->coord = &coord;
		node->index = (int)i;
		node->off_the_list = false;
		llist_push_back(&ev->waiters, &node->w_links);
		attached = i + 1;
		spinlock_release(&ev->lock);
	}

	spinlock_acquire(&coord.lock);
	if (coord.state == EVENT_COORD_TRIGGERED) {
		index = coord.triggered_index;
		spinlock_release(&coord.lock);
	} else {
		coord.state = EVENT_COORD_SLEEPING;
		running_thrd->state = THREAD_WAITING;
		spinlock_release(&coord.lock);

		sched_yield();

		spinlock_acquire(&coord.lock);
		index = coord.triggered_index;
		spinlock_release(&coord.lock);
	}

cleanup:
	for (size_t i = 0; i < attached; i++) {
		struct event_many_node *node = &many_nodes[i];
		struct event_many *ev = em[i];

		spinlock_acquire(&ev->lock);
		if (!node->off_the_list) {
			llist_node_delete(&ev->waiters, &node->w_links);
			node->off_the_list = true;
		}
		spinlock_release(&ev->lock);
	}

	kfree(many_nodes, 'NMVE');
	return index;
}

void event_trigger_many(struct event_many *em) {
	llist_t to_wake = {0};

	spinlock_acquire(&em->lock);
	__atomic_store_n(&em->state, true, __ATOMIC_RELEASE);

	for (;;) {
		llist_node_t *node = llist_pop_front(&em->waiters);
		if (node == NULL) {
			break;
		}

		struct event_many_node *many_node =
			CONTAINER_OF(node, struct event_many_node, w_links);
		many_node->off_the_list = true;

		struct event_many_coord *coord = many_node->coord;
		struct thread *waiter_thread = NULL;

		spinlock_acquire(&coord->lock);
		if (coord->state == EVENT_COORD_ARMING) {
			coord->state = EVENT_COORD_TRIGGERED;
			coord->triggered_index = many_node->index;
		} else if (coord->state == EVENT_COORD_SLEEPING) {
			coord->state = EVENT_COORD_TRIGGERED;
			coord->triggered_index = many_node->index;
			waiter_thread = coord->thrd;
		}
		spinlock_release(&coord->lock);

		if (waiter_thread != NULL) {
			llist_push_back(&to_wake, &waiter_thread->q_link);
		}
	}
	spinlock_release(&em->lock);

	LLIST_FOR_EACH_SAFE(to_wake, current, next) {
		struct thread *waiter_thread =
			CONTAINER_OF(current, struct thread, q_link);
		llist_node_delete(&to_wake, &waiter_thread->q_link);

		spinlock_acquire(&waiter_thread->lock);
		waiter_thread->state = THREAD_READY;
		spinlock_release(&waiter_thread->lock);

		sched_enqueue_thread(waiter_thread);
	}
}
