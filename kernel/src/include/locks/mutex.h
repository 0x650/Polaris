#ifndef MUTEX_H
#define MUTEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sched/sched.h>

struct mutex {
	volatile uintptr_t owner;
	struct wait_queue waiters;
};

bool mutex_try_acquire(struct mutex *mtx);
void mutex_acquire(struct mutex *mtx);
void mutex_release(struct mutex *mtx);

#endif
