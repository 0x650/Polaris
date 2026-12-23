#ifndef SIGNAL_H
#define SIGNAL_H

#include <sched/sched.h>

#if defined(__polaris__)
#include <abi-bits/signal.h>
#elif defined(__linux__)
typedef struct {
	unsigned long __sig[1024 / (8 * sizeof(long))];
} sigset_t;
typedef sigset_t __sigset_t;
#include <signal.h>
#else
#error "Fix this"
#endif

#define MAX_SIG_NUM 64

enum signal_action_type {
	SIGNAL_ACTION_TERMINATE,
	SIGNAL_ACTION_CORE,
	SIGNAL_ACTION_STOP,
	SIGNAL_ACTION_CONTINUE,
	SIGNAL_ACTION_IGNORE
};

struct signal_frame {
	registers_t regs;
	uint64_t old_sigmask;
};

static inline enum signal_action_type signum_to_signal_action(int sig) {
	switch (sig) {
		case SIGCHLD:
		case SIGURG:
		case SIGWINCH:
			return SIGNAL_ACTION_IGNORE;
		case SIGCONT:
			return SIGNAL_ACTION_CONTINUE;
		case SIGSTOP:
		case SIGTSTP:
		case SIGTTIN:
		case SIGTTOU:
			return SIGNAL_ACTION_STOP;
		case SIGQUIT:
		case SIGABRT:
		case SIGBUS:
		case SIGFPE:
		case SIGILL:
		case SIGSEGV:
		case SIGSYS:
		case SIGTRAP:
		case SIGXCPU:
		case SIGXFSZ:
			return SIGNAL_ACTION_CORE;
		default:
			return SIGNAL_ACTION_TERMINATE;
	}
}

int syscall_sigprocmask(void *ctx, int how, sigset_t *set, sigset_t *oldset);
int syscall_sigaction(void *ctx, int signum, struct sigaction *act,
					  struct sigaction *oldact);
int syscall_kill(void *ctx, int pid, int sig);
void syscall_sigreturn(void *ctx, void *new_ctx);

#endif
