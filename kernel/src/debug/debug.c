#include <asm/asm.h>
#include <debug/debug.h>
#include <io/ports.h>
#include <klibc/mem.h>
#include <klibc/printf.h>
#include <locks/spinlock.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <stdarg.h>
#include <sys/prcb.h>

bool print_to_fb = true;

static struct spinlock print_lock = {0};

extern struct page_list phys_free_pages_list;
extern struct page_list phys_zeroed_pages_list;

void kprintf(const char *fmt, ...) {
	va_list args = {0};

	va_start(args, fmt);

	spinlock_acquire(&print_lock);
	vprintf_(fmt, args);
	spinlock_release(&print_lock);

	va_end(args);
}

void smp_halt_others(void);

static bool is_in_panic = false;

void panic_(const char *filename, int line, uintptr_t ip, uintptr_t bp,
			const char *fmt, ...) {
	if (is_in_panic) {
		for (;;)
			;
	}
	// Forcefully release whoever else is holding the print lock
	spinlock_release(&print_lock);

	is_in_panic = true;
	print_to_fb = true;

	spinlock_acquire(&print_lock);

	smp_halt_others();

	printf_("\033[31mpanic: ");

	va_list args = {0};
	va_start(args, fmt);
	vprintf_(fmt, args);
	va_end(args);

	if (fmt[strlen(fmt) - 1] != '\n' && fmt[strlen(fmt) - 2] != '\n') {
		putchar_('\r');
		putchar_('\n');
	}

	printf_("Abort, Retry, Fail?\r\n");

	if (filename != NULL) {
		printf_("Panic called at %s:%d", filename, line);
	}

	struct prcb *calling_processor = prcb_query_current_processor();
	if (calling_processor != NULL) {
		printf_(" by processor %zu", calling_processor->processor_id);
	}

	printf_("\r\n");

	struct thread *running_thread = sched_get_running_thread();
	if (running_thread != NULL) {
		printf_("Running thread tid: %zu\r\n", running_thread->tid);
		printf_("Process corresponding to running thread: %s (%zu)\r\n",
				running_thread->mother_proc->name,
				running_thread->mother_proc->pid);
	}

	printf_("Free pages: %zu Zeroed pages: %zu\r\n", phys_free_pages_list.count,
			phys_zeroed_pages_list.count);

	backtrace(ip, bp);

	printf_("\033[0m");

	for (;;) {
		halt();
	}
}

void syscall_debug(void *ctx, const char *string) {
	(void)ctx;
	size_t len = strlen(string);
	if (string[len - 1] == '\n' || string[len - 2] == '\n') {
		kprintf("%s", string);
	} else {
		kprintf("%s\r\n", string);
	}
}
