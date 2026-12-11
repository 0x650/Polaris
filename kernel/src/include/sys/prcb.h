#ifndef PRCB_H
#define PRCB_H

#include <sched/sched.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__x86_64__)
#include <sys/gdt.h>

#define PROCESSOR_STACK_SIZE 0x8000

#endif

struct prcb {
	struct prcb *this;

	uintptr_t kernel_stack;
	uintptr_t user_stack;

	size_t processor_id;

#if defined(__x86_64__)
	uint32_t lapic_id;
	struct gdtr gdt;
	struct tss tss;
	struct gdt_ptr gdt_ptr;
#endif

	struct thread *idle_thread;
	struct thread *running_thread;
	struct run_queue thread_queue;

	llist_t timer_queue;
};

size_t prcb_query_processor_count(void);
struct prcb *prcb_query_processor_by_id(size_t processor_id);
struct prcb *prcb_query_current_processor(void);

void smp_halt_others(void);

#endif
