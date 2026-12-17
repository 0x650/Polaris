#ifndef SYSCALL_H
#define SYSCALL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/utsname.h>

struct syscall_entry {
	char *name;
	void *handler;
};

extern struct utsname system_uname;

int syscall_uname(void *ctx, struct utsname *buf);

#endif
