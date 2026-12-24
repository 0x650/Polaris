#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <sched/process.h>
#include <sched/thread.h>
#include <sys/prcb.h>

static size_t thread_id = 0;

struct thread *thread_new_kernel_thread(uintptr_t pc, uintptr_t arg) {
	struct thread *thrd = kmalloc(sizeof(struct thread), 'DRHT');
	if (thrd == NULL) {
		return NULL;
	}

	memzero(thrd, sizeof(struct thread));

	thrd->kernel_stack_base = (uintptr_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS');
	if (thrd->kernel_stack_base == 0) {
		kfree(thrd, 'DRHT');
		return NULL;
	}

	thrd->stack_base = thrd->kernel_stack_base;

	thrd->tid = __atomic_add_fetch(&thread_id, 1, __ATOMIC_SEQ_CST);
	thrd->state = THREAD_READY;
	thrd->type = THREAD_TYPE_NORMAL;

	thread_setup_context(&thrd->registers, false, thrd->stack_base,
						 PROCESSOR_STACK_SIZE, pc, arg);

	thrd->mother_proc = kernel_process;

	mutex_acquire(&thrd->mother_proc->lock);
	llist_push_back(&thrd->mother_proc->threads, &thrd->p_link);
	thrd->mother_proc->thread_count++;
	mutex_release(&thrd->mother_proc->lock);

	return thrd;
}

struct thread *thread_new_user_thread(struct process *mother_proc, uintptr_t pc,
									  uintptr_t arg, uintptr_t stack_base,
									  size_t stack_size) {
	struct thread *thrd = kmalloc(sizeof(struct thread), 'DRHT');
	if (thrd == NULL) {
		return NULL;
	}

	memzero(thrd, sizeof(struct thread));

	thrd->kernel_stack_base = (uintptr_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS');
	if (thrd->kernel_stack_base == 0) {
		kfree(thrd, 'DRHT');
		return NULL;
	}

	if (thread_setup_extended_context(thrd) < 0) {
		kfree((void *)thrd->kernel_stack_base, 'DRHT');
		kfree(thrd, 'DRHT');
		return NULL;
	}

	thrd->stack_base = stack_base;

	thrd->tid = __atomic_add_fetch(&thread_id, 1, __ATOMIC_SEQ_CST);
	thrd->state = THREAD_READY;
	thrd->type = THREAD_TYPE_NORMAL;

	thread_setup_context(&thrd->registers, true, stack_base, stack_size, pc,
						 arg);

	thrd->mother_proc = mother_proc;

	mutex_acquire(&thrd->mother_proc->lock);
	llist_push_back(&thrd->mother_proc->threads, &thrd->p_link);
	thrd->mother_proc->thread_count++;
	mutex_release(&thrd->mother_proc->lock);

	return thrd;
}

struct thread *thread_new_user_thread_given_context(struct process *mother_proc,
													registers_t *regs) {
	struct thread *thrd = kmalloc(sizeof(struct thread), 'DRHT');
	if (thrd == NULL) {
		return NULL;
	}

	memzero(thrd, sizeof(struct thread));

	thrd->kernel_stack_base = (uintptr_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS');
	if (thrd->kernel_stack_base == 0) {
		kfree(thrd, 'DRHT');
		return NULL;
	}

	if (thread_setup_extended_context(thrd) < 0) {
		kfree((void *)thrd->kernel_stack_base, 'DRHT');
		kfree(thrd, 'DRHT');
		return NULL;
	}

	thrd->tid = __atomic_add_fetch(&thread_id, 1, __ATOMIC_SEQ_CST);
	thrd->state = THREAD_READY;
	thrd->type = THREAD_TYPE_NORMAL;

	thrd->registers = *regs;

	thrd->mother_proc = mother_proc;

	mutex_acquire(&thrd->mother_proc->lock);
	llist_push_back(&thrd->mother_proc->threads, &thrd->p_link);
	thrd->mother_proc->thread_count++;
	mutex_release(&thrd->mother_proc->lock);

	return thrd;
}

[[gnu::used, gnu::retain]]
struct thread *thread_new_interrupt(uintptr_t pc, uintptr_t arg) {
	struct thread *thrd = kmalloc(sizeof(struct thread), 'DRHT');
	if (thrd == NULL) {
		return NULL;
	}

	memzero(thrd, sizeof(struct thread));

	thrd->kernel_stack_base = (uintptr_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS');
	if (thrd->kernel_stack_base == 0) {
		kfree(thrd, 'DRHT');
		return NULL;
	}

	thrd->stack_base = thrd->kernel_stack_base;

	thrd->tid = __atomic_add_fetch(&thread_id, 1, __ATOMIC_SEQ_CST);
	thrd->state = THREAD_READY;
	thrd->type = THREAD_TYPE_INTERRUPT;

	thread_setup_context(&thrd->registers, false, thrd->stack_base,
						 PROCESSOR_STACK_SIZE, pc, arg);

	thrd->mother_proc = kernel_process;

	mutex_acquire(&thrd->mother_proc->lock);
	llist_push_back(&thrd->mother_proc->threads, &thrd->p_link);
	thrd->mother_proc->thread_count++;
	mutex_release(&thrd->mother_proc->lock);

	return thrd;
}

void sched_idle_loop(void);

struct thread *thread_new_idle(void) {
	struct thread *thrd = kmalloc(sizeof(struct thread), 'DRHT');
	if (thrd == NULL) {
		return NULL;
	}

	memzero(thrd, sizeof(struct thread));

	thrd->kernel_stack_base = (uintptr_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS');
	if (thrd->kernel_stack_base == 0) {
		kfree(thrd, 'DRHT');
		return NULL;
	}

	thrd->stack_base = thrd->kernel_stack_base;

	thrd->tid = 0;
	thrd->state = THREAD_IDLE;
	thrd->type = THREAD_TYPE_NORMAL;

	thread_setup_context(&thrd->registers, false, thrd->stack_base,
						 PROCESSOR_STACK_SIZE, (uintptr_t)sched_idle_loop, 0);

	return thrd;
}

void thread_destroy(struct thread *thrd) {
	kfree((void *)thrd->kernel_stack_base, 'KATS');
	thread_destroy_extended_context(thrd);
	kfree(thrd, 'DRHT');
}

void thread_exit(void) {
	struct thread *thrd = sched_get_running_thread();

	mutex_acquire(&thrd->mother_proc->lock);

	llist_node_delete(&thrd->mother_proc->threads, &thrd->p_link);
	thrd->mother_proc->thread_count--;

	mutex_release(&thrd->mother_proc->lock);

	thrd->state = THREAD_TERMINATED;
	sched_yield();
}

int syscall_thread_new(void *ctx, uintptr_t pc, uintptr_t sp) {
	(void)ctx;

	if (!virt_is_pointer_in_user_range((void *)pc)) {
		return -EFAULT;
	}

	if (!virt_is_pointer_in_user_range((void *)sp)) {
		return -EFAULT;
	}

	struct thread *thrd = thread_new_user_thread(
		sched_get_running_thread()->mother_proc, pc, 0, sp, 0);

	if (thrd == NULL) {
		return -ENOMEM;
	}

	thrd->stack_base = sp;

	sched_enqueue_new_thread(thrd);
	return (int)thrd->tid;
}

void syscall_thread_exit(void *ctx) {
	(void)ctx;
	thread_exit();
}

int syscall_gettid(void *ctx) {
	(void)ctx;
	return (int)sched_get_running_thread()->tid;
}

int syscall_thread_pointer_set(void *ctx, void *ptr) {
	(void)ctx;

	if (!virt_is_pointer_in_user_range(ptr)) {
		return -EFAULT;
	}

	sched_get_running_thread()->thread_pointer = ptr;
	thread_update_thread_pointer();

	return 0;
}
