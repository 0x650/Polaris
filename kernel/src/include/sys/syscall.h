#ifndef SYSCALL_H
#define SYSCALL_H

#include <stddef.h>
#include <stdint.h>

struct syscall_entry {
	char *name;
	void *handler;
};

#endif
