#include <bits/time.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stddef.h>
#include <sys/mman.h>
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

char *ultoa(uint64_t value, char *str, int base) {
	char *rc;
	char *ptr;
	char *low;
	// Check for supported base.
	if (base < 2 || base > 36) {
		*str = '\0';
		return str;
	}
	rc = ptr = str;
	// Remember where the numbers start.
	low = ptr;
	// The actual conversion.
	do {
		*ptr++ = "0123456789abcdefghijklmnop"
		"qrstuvwxyz"[value % base];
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
	SYSCALL_STATAT,
	SYSCALL_READ,
	SYSCALL_WRITE,
	SYSCALL_SEEK,
	SYSCALL_IOCTL,
	SYSCALL_CLOSE,
	SYSCALL_SLEEP,
	SYSCALL_FUTEX_WAIT,
	SYSCALL_FUTEX_WAKE,
	SYSCALL_MMAP,
	SYSCALL_MUNMAP,
	SYSCALL_MPROTECT,
	SYSCALL_GET_TIME,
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

ssize_t ioctl(int fd, int request, uintptr_t arg) {
	return syscall3(SYSCALL_IOCTL, fd, request, arg);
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

void *mmap(void *addr, size_t length, int protections, int flags, int fd, off_t offset) {
	return (void *)syscall6(SYSCALL_MMAP, (uintptr_t)addr, length, protections, flags, fd, offset);
}

int munmap(void *addr, size_t length) {
	return syscall2(SYSCALL_MUNMAP, (uintptr_t)addr, length);
}

int mprotect(void *addr, size_t length, int protections) {
	return syscall3(SYSCALL_MPROTECT, (uintptr_t)addr, length, protections);
}

int get_time(int clock, struct timespec *ts) {
	return syscall2(SYSCALL_GET_TIME, clock, (uintptr_t)ts);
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

mutex_t funny_mutex = 0;

void thread2(void) {
	mutex_lock(&funny_mutex);
	puts("[t2] Hello I am thread 2\r\n");
	mutex_unlock(&funny_mutex);
	thread_exit();
}

void print_time(void) {
	char time[21] = {0};
	struct timespec time_ts = {0};
	get_time(CLOCK_REALTIME, &time_ts);
	ultoa(time_ts.tv_sec, time, 10);

	char buffer[128] = {0};

	strcat(buffer, "The time is ");
	strcat(buffer, time);
	strcat(buffer, "\r\n");

	puts(buffer);
}

void thread1(void) {
	puts("[t1] Hello I am thread 1\r\n");
	mutex_lock(&funny_mutex);
	void *stack2 = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
	thread_new((uintptr_t)thread2, (uintptr_t)stack2 + 4096);

	print_time();

	struct timespec ts = {.tv_sec = 1, .tv_nsec = 0};
	sleep(&ts, NULL);
	mutex_unlock(&funny_mutex);

	print_time();

	thread_exit();
}

void _start(void) {
    puts("Hello from userspace!\r\n");

	void *stack1 = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);

	thread_new((uintptr_t)thread1, (uintptr_t)stack1 + 4096);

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
			close(fd);

			fd = openat(AT_FDCWD, "funny.txt", O_RDWR | O_CREAT, 0);
			void *mapped_file = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
			if ((ssize_t)mapped_file < -1) {
				puts("Failed to map file\r\n");
				exit(-1);
			}

			seek(fd, 4095, SEEK_SET);
			write(fd, "", 1);

			mprotect(mapped_file, 4096, PROT_READ | PROT_WRITE);

			char new_data[] = "This is a new file mmaped and written to by the child process\r\n";
			strcpy(mapped_file, new_data);

			close(fd);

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

	puts("Reading the new file now\r\n");
	fd = openat(AT_FDCWD, "funny.txt", O_RDONLY, 0);
	if (fd < 0) {
		puts("Failed to open file\r\n");
	}
	else {
		void *mapped_file = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
		if ((ssize_t)mapped_file < -1) {
			puts("Failed to map file\r\n");
		}
		else {
			puts(mapped_file);
			munmap(mapped_file, 4096);
		}
	}

    for (;;);
}
