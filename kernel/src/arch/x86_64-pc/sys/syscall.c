#include <debug/debug.h>
#include <errno.h>
#include <ipc/pipe.h>
#include <mm/mmap.h>
#include <sched/futex.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/signal.h>
#include <sched/thread.h>
#include <sched/timer.h>
#include <sys/isr.h>
#include <sys/syscall.h>
#include <vfs/poll.h>

#define SYSCALL(x) {.name = #x, .handler = x}

// clang-format off
struct syscall_entry syscall_table[] = {
	SYSCALL(syscall_debug),
	SYSCALL(syscall_exit),
	SYSCALL(syscall_thread_exit),
	SYSCALL(syscall_fork),
	SYSCALL(syscall_thread_new),
	SYSCALL(syscall_waitpid),
	SYSCALL(syscall_exec),
	SYSCALL(syscall_thread_pointer_set),
	SYSCALL(syscall_getpid),
	SYSCALL(syscall_getppid),
	SYSCALL(syscall_gettid),
	SYSCALL(syscall_openat),
	SYSCALL(syscall_statat),
	SYSCALL(syscall_readlinkat),
	SYSCALL(syscall_unlinkat),
	SYSCALL(syscall_read),
	SYSCALL(syscall_write),
	SYSCALL(syscall_seek),
	SYSCALL(syscall_ioctl),
	SYSCALL(syscall_fcntl),
	SYSCALL(syscall_close),
	SYSCALL(syscall_getcwd),
	SYSCALL(syscall_readdir),
	SYSCALL(syscall_chdir),
	SYSCALL(syscall_dup3),
	SYSCALL(syscall_fsync),
	SYSCALL(syscall_sync),
	SYSCALL(syscall_ppoll),
	SYSCALL(syscall_sleep),
	SYSCALL(syscall_futex_wait),
	SYSCALL(syscall_futex_wake),
	SYSCALL(syscall_mmap),
	SYSCALL(syscall_munmap),
	SYSCALL(syscall_mprotect),
	SYSCALL(syscall_get_time),
	SYSCALL(syscall_uname),
	SYSCALL(syscall_pipe),
	SYSCALL(syscall_sigprocmask),
	SYSCALL(syscall_sigaction),
	SYSCALL(syscall_sigreturn),
	SYSCALL(syscall_kill),
};
// clang-format on

#define TABLE_SIZE sizeof(syscall_table) / sizeof(syscall_table[0])

void syscall_handler(registers_t *regs) {
	if (regs->rax >= TABLE_SIZE) {
#ifdef SYSCALL_TRACE
		kprintf("%s (%d, %d) made an unknown syscall %zu\r\n",
				sched_get_running_thread()->mother_proc->name,
				sched_get_running_thread()->mother_proc->pid,
				sched_get_running_thread()->tid, regs->rax);
#endif

		regs->rax = -EINVAL;
		return;
	}

	struct syscall_entry entry = syscall_table[regs->rax];

#ifdef SYSCALL_TRACE
	kprintf("%s (%d, %d) made syscall %s\r\n",
			sched_get_running_thread()->mother_proc->name,
			sched_get_running_thread()->mother_proc->pid,
			sched_get_running_thread()->tid, entry.name);
#endif

	size_t (*fn)(registers_t *regs, size_t one, size_t two, size_t three,
				 size_t four, size_t five, size_t six) = entry.handler;

	regs->rax = fn(regs, regs->rdi, regs->rsi, regs->rdx, regs->r10, regs->r8,
				   regs->r9);

#ifdef SYSCALL_TRACE
	kprintf("%s (%d, %d) made syscall %s which returned %d\r\n",
			sched_get_running_thread()->mother_proc->name,
			sched_get_running_thread()->mother_proc->pid,
			sched_get_running_thread()->tid, entry.name, regs->rax);
#endif
}
