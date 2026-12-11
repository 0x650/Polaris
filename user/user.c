#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stddef.h>
#include "types.h"

typedef atomic_int mutex_t;

uint64_t syscall0(uint64_t syscall_number);
uint64_t syscall1(uint64_t syscall_number, uint64_t args0);
uint64_t syscall2(uint64_t syscall_number, uint64_t args0,
						uint64_t args1);
uint64_t syscall3(uint64_t syscall_number, uint64_t args0,
						uint64_t args1, uint64_t args2);
uint64_t syscall4(uint64_t syscall_number, uint64_t args0,
						uint64_t args1, uint64_t args2, uint64_t args3);
uint64_t syscall5(uint64_t syscall_number, uint64_t args0,
						uint64_t args1, uint64_t args2, uint64_t args3,
						uint64_t args4);
uint64_t syscall6(uint64_t syscall_number, uint64_t args0,
						uint64_t args1, uint64_t args2, uint64_t args3,
						uint64_t args4, uint64_t args5);

char *ltoa(int64_t value, char *str, int base) {
	char *rc;
	char *ptr;
	char *low;
	// Check for supported base.
	if (base < 2 || base > 36) {
		*str = '\0';
		return str;
	}
	rc = ptr = str;
	// Set '-' for negative decimals.
	if (value < 0 && base == 10) {
		*ptr++ = '-';
	}
	// Remember where the numbers start.
	low = ptr;
	// The actual conversion.
	do {
		// Modulo is negative for negative value. This trick makes abs()
		// unnecessary.
		*ptr++ = "zyxwvutsrqponmlkjihgfedcba9876543210123456789abcdefghijklmnop"
		"qrstuvwxyz"[35 + value % base];
		value /= base;
	} while (value);
	// Terminating the string.
	*ptr-- = '\0';
	// Invert the numbers.
	while (low < ptr) {
		char tmp = *low;
		*low++ = *ptr;
		*ptr-- = tmp;
	}
	return rc;
}

size_t strlen(const char *s) {
	const char *a = s;
	for (; *s; s++)
		;
	return s - a;
}


char *strcpy(char *restrict d, const char *restrict s) {
	for (; (*d = *s); s++, d++)
		;

	return d;
}


char *strcat(char *restrict dest, const char *restrict src) {
	strcpy(dest + strlen(dest), src);
	return dest;
}

enum SYSCALL_NUMBERS {
	SYSCALL_DEBUG = 0,
	SYSCALL_EXIT,
	SYSCALL_THREAD_EXIT,
	SYSCALL_FORK,
	SYSCALL_THREAD_NEW,
	SYSCALL_WAITPID,
	SYSCALL_EXEC,
	SYSCALL_THREAD_POINTER_SET,
	SYSCALL_GETPID,
	SYSCALL_GETPPID,
	SYSCALL_GETTID,
	SYSCALL_OPENAT,
	SYSCALL_READ,
	SYSCALL_WRITE,
	SYSCALL_SEEK,
	SYSCALL_CLOSE,
	SYSCALL_SLEEP,
	SYSCALL_FUTEX_WAIT,
	SYSCALL_FUTEX_WAKE,
};

void puts(const char *string) {
    syscall1(SYSCALL_DEBUG, (uintptr_t)string);
}

void exit(int status) {
	syscall1(SYSCALL_EXIT, status);
}

void thread_exit(void) {
	syscall0(SYSCALL_THREAD_EXIT);
}

int fork(void) {
	return syscall0(SYSCALL_FORK);
}

int thread_new(uintptr_t pc, uintptr_t sp) {
	return syscall2(SYSCALL_THREAD_NEW, pc, sp);
}

int waitpid(int pid, int *status, int options) {
	return syscall3(SYSCALL_WAITPID, pid, (uintptr_t)status, options);
}

int openat(int dirfd, const char *path, int flags, mode_t mode) {
	return syscall4(SYSCALL_OPENAT, dirfd, (uintptr_t)path, flags, mode);
}

ssize_t read(int fd, void *buffer, size_t length) {
	return syscall3(SYSCALL_READ, fd, (uintptr_t)buffer, length);
}

ssize_t write(int fd, const void *buffer, size_t length) {
	return syscall3(SYSCALL_WRITE, fd, (uintptr_t)buffer, length);
}

ssize_t seek(int fd, off_t offset, int whence) {
	return syscall3(SYSCALL_SEEK, fd, offset, whence);
}

int close(int fd) {
	return syscall1(SYSCALL_CLOSE, fd);
}

int sleep(struct timespec *request, struct timespec *remaining) {
	return syscall2(SYSCALL_SLEEP, (uintptr_t)request, (uintptr_t)remaining);
}

int futex_wait(void *ptr, int val, struct timespec *timeout) {
	return syscall3(SYSCALL_FUTEX_WAIT, (uintptr_t)ptr, val, (uintptr_t)timeout);
}

int futex_wake(void *ptr) {
	return syscall1(SYSCALL_FUTEX_WAKE, (uintptr_t)ptr);
}

void mutex_lock(mutex_t *m) {
	while (atomic_exchange(m, 1) == 1) {
		futex_wait(m, 1, NULL);
	}
}

void mutex_unlock(mutex_t *m) {
	atomic_store(m, 0);
	futex_wake(m);
}

char stack1[4096] = {0};
char stack2[4096] = {0};

mutex_t funny_mutex = 0;

void thread2(void) {
	mutex_lock(&funny_mutex);
	puts("[t2] Hello I am thread 2\r\n");
	mutex_unlock(&funny_mutex);
	thread_exit();
}

void thread1(void) {
	puts("[t1] Hello I am thread 1\r\n");
	mutex_lock(&funny_mutex);
	thread_new((uintptr_t)thread2, (uintptr_t)&stack2[sizeof(stack2)]);
	struct timespec ts = {.tv_sec = 1, .tv_nsec = 0};
	sleep(&ts, NULL);
	mutex_unlock(&funny_mutex);
	thread_exit();
}

void _start(void) {
    puts("Hello from userspace!\r\n");

	thread_new((uintptr_t)thread1, (uintptr_t)&stack1[sizeof(stack1)]);

	int fd = openat(AT_FDCWD, "/root/hi.txt", O_RDWR, 0);
	if (fd < 0) {
		puts("Failed to open file\r\n");
	}
	else {
		int pid = fork();
		if (pid == 0) {
			puts("[child] Hello I am the child process!\r\n");
			char buffer[256] = {0};
			puts("[child] Reading the file\r\n");
			int ret = read(fd, buffer, sizeof(buffer));
			if (ret < 0) {
				puts("[child] Failed to read file\r\n");
			}
			else {
				buffer[ret] = '\0';
				puts(buffer);
			}
			puts("[child] Appending data to the file\r\n");
			seek(fd, -1, SEEK_CUR);
			char data[] = " This was written by the forked child process!\r\n";
			ret = write(fd, data, sizeof(data));
			if (ret < 0) {
				puts("Failed to write to file\r\n");
			}
			puts("[child] bye bye!\r\n");
			exit(0);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		puts("Hello I am the parent process!\r\n");
		char buffer[256] = {0};
		puts("Reading the file\r\n");
		int ret = read(fd, buffer, sizeof(buffer));
		if (ret < 0) {
			puts("Failed to read file\r\n");
		}
		else {
			buffer[ret] = '\0';
			puts(buffer);
		}
	}
	close(fd);

    for (;;);
}
