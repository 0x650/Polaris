#include <asm/asm.h>
#include <debug/debug.h>
#include <errno.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>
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

	proc->root_node = vfs_root;
	proc->cwd_node = vfs_root;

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

	for (size_t i = 0; i < MAX_RESOURCE_HANDLES; i++) {
		struct resource_handle *handle = proc->res_handles[i];
		if (handle != NULL) {
			vfs_close(handle);
		}
	}

	vfs_close(proc->executable_handle);

	mutex_release(&proc->lock);

	struct process *parent = proc->parent_proc;

	struct address_space *addr_space = proc->addr_space;

	if (terminating_self) {
		cli();
		virt_load_directory(kernel_address_space.directory_base);
		proc->addr_space = &kernel_address_space;
		sti();
	}

	virt_destroy_address_space(addr_space);

	if (terminating_self) {
		cli();
	}
	event_trigger(&proc->termination_event);
	if (parent != NULL) {
		event_trigger(&parent->child_termination_event);
	}

	if (terminating_self) {
		sched_get_running_thread()->state = THREAD_TERMINATED;
		sti();
		sched_yield();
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
			struct process *child =
				CONTAINER_OF(current, struct process, c_links);
			llist_node_delete(&proc->child_procs, current);
			llist_push_back(&init_process->child_procs, current);
			init_process->child_proc_count++;
			child->parent_proc = init_process;
		}
		mutex_release(&init_process->lock);
	}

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

struct process *process_get_process_by_pid(size_t pid) {
	mutex_acquire(&process_list_lock);

	LLIST_FOR_EACH_SAFE(process_list, current, next) {
		struct process *proc = CONTAINER_OF(current, struct process, p_links);
		if (proc->pid == pid) {
			mutex_release(&process_list_lock);
			return proc;
		}
	}

	mutex_release(&process_list_lock);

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

	forked_process->cwd_node = running_proc->cwd_node;
	forked_process->root_node = running_proc->root_node;

	for (size_t i = 0; i < MAX_RESOURCE_HANDLES; i++) {
		struct resource_handle *handle = running_proc->res_handles[i];
		if (handle != NULL) {
			struct resource_handle *clone = vfs_clone_handle(handle);
			if (clone == NULL) {
				process_destroy(forked_process);
				return -ENOMEM;
			}
			forked_process->res_handles[i] = clone;
		}
	}

	forked_process->executable_handle =
		vfs_clone_handle(running_proc->executable_handle);

	if (forked_process->executable_handle == NULL) {
		process_destroy(forked_process);
		return -ENOMEM;
	}

	struct thread *forked_thread =
		thread_new_user_thread_given_context(forked_process, regs);

	if (forked_thread == NULL) {
		process_destroy(forked_process);
		return -ENOMEM;
	}

	thread_save_extended_context(forked_thread);
#if defined(__x86_64__)
	forked_thread->registers.rax = 0;
#endif

	forked_thread->thread_pointer = running_thread->thread_pointer;

	sched_enqueue_new_thread(forked_thread);

	return forked_process->pid;
}

void syscall_exit(void *ctx, int status) {
	(void)ctx;
	sched_get_running_thread()->mother_proc->exit_status = (status & 0xFF) << 8;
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
		return -ESRCH;
	}

	if ((options & WNOHANG) != 0) {
		if (!event_test(&child_process->termination_event)) {
			return 0;
		}
	} else {
		event_wait(&child_process->termination_event);
	}

	ret = child_process->pid;
	*status = (child_process->exit_status & 0xff) << 8;
	process_destroy(child_process);
	return ret;
}

// TODO: This syscall does not currently check if the pointers passed in
// argv/envp or the path is valid
int syscall_exec(void *ctx, const char *path, char **argv, char **envp) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct address_space *old_address_space = running_proc->addr_space;

	struct address_space *new_address_space = virt_new_address_space();
	if (new_address_space == NULL) {
		return -ENOMEM;
	}

	struct resource_handle *executable_handle = NULL;
	int ret = vfs_open(running_proc->root_node, running_proc->cwd_node, path,
					   O_RDONLY, 0, &executable_handle);
	if (ret < 0) {
		virt_destroy_address_space(new_address_space);
		return ret;
	}

	struct auxval auxv = {0};
	const char *ld_path = NULL;
	ret = elf_load_user_binary(new_address_space, executable_handle->res, &auxv,
							   0, &ld_path);

	if (ret < 0) {
		vfs_close(executable_handle);
		virt_destroy_address_space(new_address_space);
		return ret;
	}

	uintptr_t entry_point = auxv.at_entry;

	if (ld_path != NULL) {
		struct auxval ld_auxv = {0};
		struct resource_handle *ld_handle = NULL;
		ret = vfs_open(NULL, NULL, ld_path, O_RDONLY, 0, &ld_handle);
		if (ret < 0) {
			vfs_close(executable_handle);
			virt_destroy_address_space(new_address_space);
			return ret;
		}

		ret = elf_load_user_binary(new_address_space, ld_handle->res, &ld_auxv,
								   0x40000000, &ld_path);
		if (ret < 0) {
			vfs_close(executable_handle);
			virt_destroy_address_space(new_address_space);
			return ret;
		}

		kfree(ld_path, 'DLFE');

		entry_point = ld_auxv.at_entry;

		vfs_close(ld_handle);
	}

	ret = mmap_map_anon_range(new_address_space, VIRT_USER_STACK_ADDRESS,
							  VIRT_USER_STACK_SIZE, PROT_WRITE | PROT_READ,
							  MAP_PRIVATE, true);
	if (ret < 0) {
		vfs_close(executable_handle);
		virt_destroy_address_space(new_address_space);
		return ret;
	}

	uintptr_t sp = 0;
	ret =
		virt_setup_stack_for_exec(new_address_space, VIRT_USER_STACK_ADDRESS,
								  VIRT_USER_STACK_SIZE, argv, envp, &auxv, &sp);

	if (ret < 0) {
		vfs_close(executable_handle);
		virt_destroy_address_space(new_address_space);
		return ret;
	}

	kfree(running_proc->name, 'NCRP');
	running_proc->name = kmalloc(strlen(path) + 1, 'NCRP');
	strcpy(running_proc->name, path);

	struct resource_handle *old_executable_handle =
		running_proc->executable_handle;

	running_proc->executable_handle = executable_handle;

	cli();

	running_proc->addr_space = new_address_space;
	virt_load_directory(running_proc->addr_space->directory_base);

	sti();

	vfs_close(old_executable_handle);

	virt_destroy_address_space(old_address_space);

	mutex_acquire(&running_proc->lock);
	for (size_t i = 0; i < MAX_RESOURCE_HANDLES; i++) {
		struct resource_handle *handle = running_proc->res_handles[i];
		if (handle != NULL && (handle->flags & O_CLOEXEC) != 0) {
			vfs_close(handle);
			running_proc->res_handles[i] = NULL;
		}
	}
	mutex_release(&running_proc->lock);

	cli();
	running_thread->state = THREAD_READY;
	thread_setup_context(&running_thread->registers, true, sp, 0, entry_point,
						 0);
	sti();

	sched_yield();

	PANIC("Should not reach here if exec was successful");

	return 0;
}

int syscall_getpid(void *ctx) {
	(void)ctx;

	return (int)sched_get_running_thread()->mother_proc->pid;
}

int syscall_getppid(void *ctx) {
	(void)ctx;

	return (int)(sched_get_running_thread()->mother_proc->parent_proc != NULL
					 ? sched_get_running_thread()->mother_proc->parent_proc->pid
					 : 0);
}
