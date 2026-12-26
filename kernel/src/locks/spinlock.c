#include <asm/asm.h>
#include <debug/debug.h>
#include <locks/spinlock.h>
#include <stdatomic.h>

[[gnu::used, gnu::retain]]
bool spinlock_try_acquire(struct spinlock *spin) {
	bool saved = int_toggle(false);
	if (__atomic_test_and_set(&spin->locked, __ATOMIC_ACQUIRE)) {
		int_toggle(saved);
		return false;
	}
	spin->int_save = saved;
	spin->owner = (uintptr_t)__builtin_return_address(0);
	return true;
}

void spinlock_acquire(struct spinlock *spin) {
	bool saved = int_toggle(false);
	size_t deadlock_counter = 0;
	while (__atomic_test_and_set(&spin->locked, __ATOMIC_ACQUIRE)) {
		if (++deadlock_counter >= 100000000) {
			PANIC("Possible deadlock at %p? Last owner: %p\r\n",
				  __builtin_return_address(0), spin->owner);
		}
		pause();
	}
	spin->int_save = saved;
	spin->owner = (uintptr_t)__builtin_return_address(0);
}

void spinlock_release(struct spinlock *spin) {
	bool saved = spin->int_save;
	spin->owner = 0;
	__atomic_clear(&spin->locked, __ATOMIC_RELEASE);
	int_toggle(saved);
}
