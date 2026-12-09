#include <debug/debug.h>
#include <errno.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sys/isr.h>
#include <sys/syscall.h>

#define SYSCALL(x) {.name = #x, .handler = x}

// clang-format off
struct syscall_entry syscall_table[] = {
	SYSCALL(syscall_debug),
	SYSCALL(syscall_exit),
	SYSCALL(syscall_thread_exit),
	SYSCALL(syscall_fork),
	SYSCALL(syscall_thread_new),
	SYSCALL(syscall_waitpid)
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
	size_t (*fn)(registers_t *regs, size_t one, size_t two, size_t three,
				 size_t four, size_t five, size_t six) = entry.handler;

	regs->rax = fn(regs, regs->rdi, regs->rsi, regs->rdx, regs->r10, regs->r8,
				   regs->r9);

#ifdef SYSCALL_TRACE
	kprintf("%s (%d, %d) made syscall %s which returned %zu\r\n",
			sched_get_running_thread()->mother_proc->name,
			sched_get_running_thread()->mother_proc->pid,
			sched_get_running_thread()->tid, entry.name, regs->rax);
#endif
}
