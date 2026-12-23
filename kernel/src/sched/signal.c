#include <debug/debug.h>
#include <errno.h>
#include <klibc/mem.h>
#include <mm/virt.h>
#include <sched/process.h>
#include <sched/signal.h>
#include <sched/thread.h>

#define UNBLOCKABLE_MASK ((1ULL << (SIGKILL - 1)) | (1ULL << (SIGSTOP - 1)))

int syscall_sigprocmask(void *ctx, int how, sigset_t *set, sigset_t *oldset) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (set != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, set,
								   sizeof(sigset_t))) {
			return -EFAULT;
		}

		if (how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK) {
			return -EINVAL;
		}
	}

	if (oldset != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, oldset,
								   sizeof(sigset_t))) {
			return -EFAULT;
		}
	}

	uint64_t new_mask = 0;
	if (set != NULL) {
		new_mask = set->__sig[0];
	}

	uint64_t old_mask = running_thread->sigmask;

	if (set != NULL) {
		switch (how) {
			case SIG_BLOCK:
				running_thread->sigmask |= new_mask;
				break;
			case SIG_UNBLOCK:
				running_thread->sigmask &= ~new_mask;
				break;
			case SIG_SETMASK:
				running_thread->sigmask = new_mask;
				break;
			default:
				return -EINVAL;
		}
		running_thread->sigmask &= ~UNBLOCKABLE_MASK;
	}

	if (oldset != NULL) {
		memzero(oldset, sizeof(sigset_t));
		oldset->__sig[0] = old_mask;
	}

	return 0;
}

int syscall_sigaction(void *ctx, int signum, struct sigaction *act,
					  struct sigaction *oldact) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (signum < 1 || signum > MAX_SIG_NUM) {
		return -EINVAL;
	}

	if (act != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, act,
								   sizeof(struct sigaction))) {
			return -EFAULT;
		}

		if (signum == SIGKILL || signum == SIGSTOP) {
			return -EINVAL;
		}

		act->sa_mask.__sig[0] &= ~UNBLOCKABLE_MASK;
	}

	if (oldact != NULL) {
		if (!virt_validate_pointer(running_proc->addr_space, oldact,
								   sizeof(struct sigaction))) {
			return -EFAULT;
		}
	}

	mutex_acquire(&running_proc->lock);
	struct sigaction old_handler = running_proc->sigactions[signum - 1];
	mutex_release(&running_proc->lock);

	if (act != NULL) {
		mutex_acquire(&running_proc->lock);
		running_proc->sigactions[signum - 1] = *act;
		mutex_release(&running_proc->lock);
	}

	if (oldact != NULL) {
		*oldact = old_handler;
	}

	return 0;
}

void syscall_sigreturn(void *ctx, void *new_ctx) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	thread_restore_from_context(running_thread, new_ctx);

	PANIC("Should not reach here if sigreturn was successful");
}

int syscall_kill(void *ctx, int pid, int sig) {
	(void)ctx;

	if (sig < 0 || sig > MAX_SIG_NUM) {
		return -EINVAL;
	}

	if (pid <= 0) {
		return -ENOSYS;
	}

	struct process *target_process = process_get_process_by_pid(pid);
	if (target_process == NULL) {
		return -ESRCH;
	}

	if (sig == 0) {
		return 0;
	}

	if (sig == SIGKILL) {
		target_process->exit_status = sig & 0x7F;
		process_terminate(target_process);
	}

	return -ENOSYS;
}
