#include <asm/asm.h>
#include <stdint.h>
#include <x86.h>

void halt(void) {
	asm volatile("hlt");
}

void cli(void) {
	asm volatile("cli");
}

void sti(void) {
	asm volatile("sti");
}

void pause(void) {
	asm volatile("pause");
}

void nop(void) {
	asm volatile("nop");
}

void dbgbrk(void) {
	asm volatile("int 3");
}

bool int_state(void) {
	uint64_t flags = 0;
	asm volatile("pushfq; pop %0" : "=rm"(flags)::"memory");
	return (flags & RFLAGS_IF) != 0;
}

bool int_toggle(bool state) {
	bool ret = int_state();
	if (state) {
		sti();
	} else {
		cli();
	}
	return ret;
}
