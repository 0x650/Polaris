#ifndef SCHED_H
#define SCHED_H

#include <handover.h>
#include <klibc/llist.h>
#include <klibc/rbtree.h>
#include <locks/spinlock.h>
#include <sched/thread.h>

struct run_queue {
	struct spinlock lock;

	size_t count;

	llist_t interrupt_ready_queue;
	llist_t ready_queue;
};

struct wait_queue {
	struct spinlock lock;

	size_t count;

	llist_t wait_queue;
};

struct thread *sched_get_running_thread(void);

void sched_push_thread_to_queue(struct run_queue *queue, struct thread *thrd);
struct thread *sched_pop_thread_from_queue(struct run_queue *queue);

void sched_enqueue_thread(struct thread *thrd);
void sched_enqueue_new_thread(struct thread *thrd);

void sched_push_running_thread_to_wait_queue(struct wait_queue *queue);
void sched_wake_up_wait_queue(struct wait_queue *queue);
void sched_wake_up_thread_in_wait_queue(struct wait_queue *queue,
										struct thread *thrd);
void sched_pop_thread_in_wait_queue(struct wait_queue *queue);

void sched_arch_request_yield(void);
void sched_yield(void);

void sched_init(struct handover *handover);

#endif
