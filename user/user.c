#include <stdint.h>
#include <stddef.h>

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


void puts(const char *string) {
    syscall1(0, (uintptr_t)string);
}

void exit(int status) {
	syscall1(1, status);
}

void thread_exit(void) {
	syscall0(2);
}

int fork(void) {
	return syscall0(3);
}

int thread_new(uintptr_t pc, uintptr_t sp) {
	return syscall2(4, pc, sp);
}

int waitpid(int pid, int *status, int options) {
	return syscall3(5, pid, (uintptr_t)status, options);
}

char stack[4096] = {0};

void thread_test(void) {
	puts("Hello I am a cool thread\r\n");
	thread_exit();
}

void _start(void) {
    puts("Hello from userspace!\r\n");

	int status = 0;
	char buffer[128] = {0};

	thread_new((uintptr_t)thread_test, (uintptr_t)&stack[4095]);

	int pid = fork();

	if (pid == 0) {
		puts("Hello I am the child process!\r\n");
		exit(650);
	}

	else if (pid < 0) {
		char *t = strcpy(buffer, "Failed to fork: ");
		ltoa(pid, t, 10);
		puts(buffer);
	}

	else {
		puts("Going to wait on child now\r\n");
		int ret = waitpid(pid, &status, 0);
		char *t = strcpy(buffer, "Child exited with: ");
		ltoa(status, t, 10);
		puts(buffer);
		puts("\r\n");
	}

    for (;;);
}
