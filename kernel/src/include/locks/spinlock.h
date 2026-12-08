#ifndef SPINLOCK_H
#define SPINLOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct spinlock {
	volatile int locked;
	uintptr_t owner;
	bool int_save;
};

bool spinlock_try_acquire(struct spinlock *spin);
void spinlock_acquire(struct spinlock *spin);
void spinlock_release(struct spinlock *spin);

#endif
