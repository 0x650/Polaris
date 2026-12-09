#include <debug/debug.h>
#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <sched/process.h>
#include <sched/sched.h>

llist_t process_list = {0};
static struct mutex process_list_lock = {0};

struct process *kernel_process = NULL;
struct process *init_process = NULL;

static size_t process_id = 0;

struct process *
process_new_given_address_space(char *name, struct process *parent_proc,
								struct address_space *addr_space) {
	struct process *proc = kmalloc(sizeof(struct process), 'CORP');
	if (proc == NULL) {
		return NULL;
	}

	memzero(proc, sizeof(struct process));

	proc->name = kmalloc(strlen(name) + 1, 'NCRP');
	if (proc->name == NULL) {
		kfree(proc, 'CORP');
		return NULL;
	}

	strcpy(proc->name, name);
	proc->pid = __atomic_fetch_add(&process_id, 1, __ATOMIC_SEQ_CST);
	proc->state = PROCESS_READY;

	proc->addr_space = addr_space;

	mutex_acquire(&process_list_lock);
	llist_push_back(&process_list, &proc->p_links);
	mutex_release(&process_list_lock);

	event_reset(&proc->termination_event);
	event_reset(&proc->child_termination_event);

	if (parent_proc != NULL) {
		proc->parent_proc = parent_proc;
		mutex_acquire(&parent_proc->lock);
		llist_push_back(&parent_proc->child_procs, &proc->c_links);
		parent_proc->child_proc_count++;
		mutex_release(&parent_proc->lock);
	}

	return proc;
}

void process_terminate(struct process *proc) {
	if (proc->pid <= 1) {
		PANIC("Attempted to terminate %s process!", proc->name);
	}

	bool terminating_self = sched_get_running_thread()->mother_proc == proc;

	mutex_acquire(&proc->lock);

	proc->state = PROCESS_ZOMBIE;
	LLIST_FOR_EACH_SAFE(proc->threads, current, next) {
		struct thread *thrd = CONTAINER_OF(current, struct thread, p_link);
		if (thrd != sched_get_running_thread()) {
			spinlock_acquire(&thrd->lock);
			thrd->state = THREAD_TERMINATED;
			spinlock_release(&thrd->lock);
		}
	}

	mutex_release(&proc->lock);

	struct process *parent = proc->parent_proc;

	event_trigger(&proc->termination_event);
	if (proc->parent_proc != NULL) {
		event_trigger(&parent->child_termination_event);
	}

	if (terminating_self) {
		thread_exit();
	}
}

void process_destroy(struct process *proc) {
	kfree(proc->name, 'NCRP');

	mutex_acquire(&process_list_lock);
	llist_node_delete(&process_list, &proc->p_links);
	mutex_release(&process_list_lock);

	if (proc->parent_proc != NULL) {
		mutex_acquire(&proc->parent_proc->lock);
		llist_node_delete(&proc->parent_proc->child_procs, &proc->c_links);
		proc->parent_proc->child_proc_count--;
		mutex_release(&proc->parent_proc->lock);
	}

	if (proc->child_proc_count > 0 && init_process != NULL) {
		mutex_acquire(&init_process->lock);
		LLIST_FOR_EACH_SAFE(proc->child_procs, current, next) {
			llist_node_delete(&proc->child_procs, current);
			llist_push_back(&init_process->child_procs, current);
			init_process->child_proc_count++;
		}
		mutex_release(&init_process->lock);
	}

	virt_destroy_address_space(proc->addr_space);

	kfree(proc, 'CORP');
}

struct process *
process_get_recently_terminated_child_process(struct process *proc) {
	mutex_acquire(&proc->lock);

	LLIST_FOR_EACH_SAFE(proc->child_procs, current, next) {
		struct process *child_proc =
			CONTAINER_OF(current, struct process, c_links);
		if (child_proc->state == PROCESS_ZOMBIE) {
			mutex_release(&proc->lock);
			return child_proc;
		}
	}

	mutex_release(&proc->lock);

	return NULL;
}

struct process *process_get_child_process_by_pid(struct process *proc,
												 size_t pid) {
	mutex_acquire(&proc->lock);

	LLIST_FOR_EACH_SAFE(proc->child_procs, current, next) {
		struct process *child_proc =
			CONTAINER_OF(current, struct process, c_links);
		if (child_proc->pid == pid) {
			mutex_release(&proc->lock);
			return child_proc;
		}
	}

	mutex_release(&proc->lock);

	return NULL;
}

int syscall_fork(registers_t *regs) {
	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct address_space *forked_address_space =
		virt_clone_address_space(running_proc->addr_space);

	if (forked_address_space == NULL) {
		return -ENOMEM;
	}

	struct process *forked_process = process_new_given_address_space(
		running_proc->name, running_proc, forked_address_space);

	if (forked_process == NULL) {
		virt_destroy_address_space(forked_address_space);
		return -ENOMEM;
	}

	struct thread *forked_thread =
		thread_new_user_thread_given_context(forked_process, regs);

	if (forked_thread == NULL) {
		process_destroy(forked_process);
		return -ENOMEM;
	}

#if defined(__x86_64__)
	forked_thread->registers.rax = 0;
#endif

	sched_enqueue_new_thread(forked_thread);

	return forked_process->pid;
}

void syscall_exit(void *ctx, int status) {
	(void)ctx;
	sched_get_running_thread()->mother_proc->exit_status = status;
	process_terminate(sched_get_running_thread()->mother_proc);
}

#define WNOHANG 1

int syscall_waitpid(void *ctx, int pid, int *status, int options) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	int ret = 0;

	if (!virt_validate_pointer(running_proc->addr_space, status, sizeof(int))) {
		return -EFAULT;
	}

	if (running_proc->child_proc_count == 0) {
		return -ECHILD;
	}

	if (pid == -1) {
		if ((options & WNOHANG) != 0) {
			if (!event_test(&running_proc->child_termination_event)) {
				return 0;
			}
		} else {
			event_wait(&running_proc->child_termination_event);
		}

		event_reset(&running_proc->child_termination_event);

		struct process *terminated_process =
			process_get_recently_terminated_child_process(running_proc);

		if (terminated_process == NULL) {
			return -ECHILD;
		}

		ret = terminated_process->pid;
		*status = terminated_process->exit_status;
		process_destroy(terminated_process);
		return ret;
	}

	struct process *child_process =
		process_get_child_process_by_pid(running_proc, pid);

	if (child_process == NULL) {
		return -ECHILD;
	}

	if ((options & WNOHANG) != 0) {
		if (!event_test(&child_process->termination_event)) {
			return 0;
		}
	} else {
		event_wait(&child_process->termination_event);
	}

	ret = child_process->pid;
	*status = child_process->exit_status;
	process_destroy(child_process);
	return ret;
}
