#ifndef FUTEX_H
#define FUTEX_H

#include <sched/sched.h>
#include <sched/timer.h>

struct futex_entry {
	struct wait_queue waiters;
};

int syscall_futex_wait(void *ctx, int *addr, int val, struct timespec *timeout);
int syscall_futex_wake(void *ctx, void *addr);

#endif
