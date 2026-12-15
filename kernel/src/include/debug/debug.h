#ifndef DEBUG_H
#define DEBUG_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern bool print_to_fb;

void kprintf(const char *fmt, ...);
void panic_(const char *filename, int line, uintptr_t ip, uintptr_t bp,
			const char *fmt, ...);
#define PANIC(x, ...)                                                  \
	panic_(__FILE__, __LINE__, (uintptr_t)__builtin_return_address(0), \
		   (uintptr_t)__builtin_frame_address(0), x, ##__VA_ARGS__)

#define crash_or_not() kprintf("Do we crash? %s:%d\r\n", __FILE__, __LINE__)

void syscall_debug(void *ctx, const char *string);

void backtrace(uintptr_t ip, uintptr_t bp);

#endif
