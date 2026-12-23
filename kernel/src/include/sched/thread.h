#ifndef THREAD_H
#define THREAD_H

#include <klibc/llist.h>
#include <locks/spinlock.h>
#include <reg.h>
#include <sched/signal.h>
#include <stddef.h>
#include <stdint.h>

struct process;

enum thread_state {
	THREAD_IDLE,
	THREAD_READY,
	THREAD_RUNNING,
	THREAD_WAITING,
	THREAD_SLEEPING,
	THREAD_TERMINATED,
};

enum thread_type {
	THREAD_TYPE_NORMAL,
	THREAD_TYPE_INTERRUPT,
};

struct thread {
	size_t tid;

	uint64_t last_scheduled_at;
	uint64_t first_scheduled_at;

	struct spinlock lock;

	enum thread_state state;
	enum thread_type type;

	uintptr_t kernel_stack_base;
	uintptr_t stack_base;

	registers_t registers;

	void *extended_context;
	size_t extended_context_size;

	struct process *mother_proc;

	void *thread_pointer;

	bool was_interrupted;
	uint64_t sigmask;
	uint64_t sigpending;

	llist_node_t q_link;
	llist_node_t p_link;
};

struct thread *thread_new_kernel_thread(uintptr_t pc, uintptr_t arg);
struct thread *thread_new_idle(void);

struct thread *thread_new_user_thread(struct process *mother_proc, uintptr_t pc,
									  uintptr_t arg, uintptr_t stack_base,
									  size_t stack_size);

struct thread *thread_new_interrupt(uintptr_t pc, uintptr_t arg);

struct thread *thread_new_user_thread_given_context(struct process *mother_proc,
													registers_t *regs);

void thread_setup_context(registers_t *regs, bool user, uintptr_t stack_base,
						  size_t stack_size, uintptr_t pc, uintptr_t arg);
void thread_destroy(struct thread *thrd);

int thread_setup_extended_context(struct thread *thrd);
void thread_save_extended_context(struct thread *thrd);
void thread_restore_extended_context(struct thread *thrd);
void thread_destroy_extended_context(struct thread *thrd);

void thread_restore_from_context(struct thread *thrd,
								 struct signal_frame *frame);

void thread_exit(void);

void thread_update_thread_pointer(void);

int syscall_thread_new(void *ctx, uintptr_t pc, uintptr_t sp);
void syscall_thread_exit(void *ctx);
int syscall_gettid(void *ctx);
int syscall_thread_pointer_set(void *ctx, void *ptr);

#endif
