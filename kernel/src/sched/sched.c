#include <asm/asm.h>
#include <debug/debug.h>
#include <klibc/llist.h>
#include <klibc/misc.h>
#include <locks/spinlock.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sched/timer.h>
#include <sys/prcb.h>
#include <sys/types.h>

bool sched_running = false;

void sched_push_thread_to_queue(struct run_queue *queue, struct thread *thrd) {
	spinlock_acquire(&queue->lock);

	if (thrd->type == THREAD_TYPE_INTERRUPT) {
		llist_push_back(&queue->interrupt_ready_queue, &thrd->q_link);
	} else {
		llist_push_back(&queue->ready_queue, &thrd->q_link);
		queue->count++;
	}

	spinlock_release(&queue->lock);
}

struct thread *sched_pop_thread_from_queue(struct run_queue *queue) {
	struct thread *thrd = NULL;

	spinlock_acquire(&queue->lock);

	llist_node_t *node = llist_pop_front(&queue->interrupt_ready_queue);
	if (node != NULL) {
		thrd = CONTAINER_OF(node, struct thread, q_link);
		spinlock_release(&queue->lock);
		return thrd;
	}

	if (queue->count == 0) {
		spinlock_release(&queue->lock);
		return NULL;
	}

	node = llist_pop_front(&queue->ready_queue);
	thrd = CONTAINER_OF(node, struct thread, q_link);

	queue->count--;

	spinlock_release(&queue->lock);

	return thrd;
}

static size_t sched_processor_cursor = 0;

static struct run_queue *sched_pick_best_queue(void) {
	size_t cpu_count = prcb_query_processor_count();
	size_t start =
		__atomic_fetch_add(&sched_processor_cursor, 1, __ATOMIC_SEQ_CST) %
		cpu_count;

	struct run_queue *best_queue = NULL;
	size_t smallest = SIZE_MAX;

	for (size_t i = 0; i < cpu_count; i++) {
		struct prcb *p = prcb_query_processor_by_id((start + i) % cpu_count);

		size_t load = __atomic_load_n(&p->thread_queue.count, __ATOMIC_RELAXED);
		if (p->running_thread != NULL && p->running_thread != p->idle_thread) {
			load++;
		}

		if (load < smallest) {
			smallest = load;
			best_queue = &p->thread_queue;
			if (smallest == 0) {
				break;
			}
		}
	}

	return best_queue;
}

void sched_enqueue_thread(struct thread *thrd) {
	if (thrd->type == THREAD_TYPE_INTERRUPT) {
		bool saved = int_toggle(false);

		struct prcb *processor = prcb_query_current_processor();
		sched_push_thread_to_queue(&processor->thread_queue, thrd);

		int_toggle(saved);
		return;
	}

	struct run_queue *best_queue = sched_pick_best_queue();

	sched_push_thread_to_queue(best_queue, thrd);
}

void sched_enqueue_new_thread(struct thread *thrd) {
	thrd->first_scheduled_at = timer_get_ns();

	if (thrd->type == THREAD_TYPE_INTERRUPT) {
		bool saved = int_toggle(false);

		struct prcb *processor = prcb_query_current_processor();
		sched_push_thread_to_queue(&processor->thread_queue, thrd);

		int_toggle(saved);
		return;
	}

	struct run_queue *best_queue = sched_pick_best_queue();

	sched_push_thread_to_queue(best_queue, thrd);
}

void sched_push_running_thread_to_wait_queue(struct wait_queue *queue) {
	spinlock_acquire(&queue->lock);
	llist_push_back(&queue->wait_queue, &sched_get_running_thread()->q_link);
	queue->count++;
	sched_get_running_thread()->state = THREAD_WAITING;
	spinlock_release(&queue->lock);

	sched_yield();
}

void sched_wake_up_wait_queue(struct wait_queue *queue) {
	// Save the list locally incase if the thread we wake up goes and then
	// destroys object embedding the wait queue.
	llist_t to_wake = {0};

	spinlock_acquire(&queue->lock);
	while (queue->count > 0) {
		llist_node_t *node = llist_pop_front(&queue->wait_queue);
		queue->count--;
		llist_push_back(&to_wake, node);
	}
	spinlock_release(&queue->lock);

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

void sched_wake_up_thread_in_wait_queue(struct wait_queue *queue,
										struct thread *thrd) {
	spinlock_acquire(&thrd->lock);
	if (thrd->state == THREAD_TERMINATED) {
		spinlock_release(&thrd->lock);
		thread_destroy(thrd);
		return;
	}
	thrd->state = THREAD_READY;
	spinlock_release(&thrd->lock);

	spinlock_acquire(&queue->lock);
	queue->count--;
	llist_node_delete(&queue->wait_queue, &thrd->q_link);
	spinlock_release(&queue->lock);

	sched_enqueue_thread(thrd);
}

void sched_pop_thread_in_wait_queue(struct wait_queue *queue) {
	for (;;) {
		spinlock_acquire(&queue->lock);
		if (queue->count == 0) {
			spinlock_release(&queue->lock);
			return;
		}

		llist_node_t *node = llist_pop_front(&queue->wait_queue);
		struct thread *thrd = CONTAINER_OF(node, struct thread, q_link);
		queue->count--;
		spinlock_release(&queue->lock);

		spinlock_acquire(&thrd->lock);
		if (thrd->state == THREAD_TERMINATED) {
			spinlock_release(&thrd->lock);
			thread_destroy(thrd);
			continue;
		}
		thrd->state = THREAD_READY;
		spinlock_release(&thrd->lock);

		sched_enqueue_thread(thrd);
		return;
	}
}

void sched_yield(void) {
	struct thread *running_thrd = sched_get_running_thread();

	sched_arch_request_yield();

	while (running_thrd->state != THREAD_RUNNING) {
		pause();
	}
}

void sched_idle_loop(void) {
	for (;;) {
		halt();
	}
}

void kernel_main(void);
void phys_zero_page_thread(void);
void pc_dirty_page_writer_thread(void);

void sched_init(struct handover *handover) {
	kernel_process = process_new_given_address_space("kernel_tasks", NULL,
													 &kernel_address_space);

	if (kernel_process == NULL) {
		PANIC("Failed to create kernel process");
	}

	struct thread *kernel_main_thread =
		thread_new_kernel_thread((uintptr_t)kernel_main, (uintptr_t)handover);
	if (kernel_main_thread == NULL) {
		PANIC("Failed to create kernel main thread");
	}

	struct thread *zero_page_thread =
		thread_new_kernel_thread((uintptr_t)phys_zero_page_thread, 0);
	if (zero_page_thread == NULL) {
		PANIC("Failed to create zero page thread");
	}

	struct thread *dirty_page_writer_thread =
		thread_new_kernel_thread((uintptr_t)pc_dirty_page_writer_thread, 0);
	if (dirty_page_writer_thread == NULL) {
		PANIC("Failed to create dirty page writer thread");
	}

	sched_enqueue_new_thread(kernel_main_thread);
	sched_enqueue_new_thread(zero_page_thread);
	sched_enqueue_new_thread(dirty_page_writer_thread);

	sched_running = true;
}
