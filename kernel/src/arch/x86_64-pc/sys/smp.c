#include <asm/asm.h>
#include <debug/debug.h>
#include <errno.h>
#include <klibc/mem.h>
#include <limine.h>
#include <mm/alloc.h>
#include <mm/virt.h>
#include <sched/thread.h>
#include <stdatomic.h>
#include <sys/apic.h>
#include <sys/idt.h>
#include <sys/prcb.h>
#include <sys/smp.h>
#include <x86.h>

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_mp_request mp_request = {
	.id = LIMINE_MP_REQUEST_ID, .revision = 0};

static struct prcb *processors = NULL;
static size_t processor_count = 0;
static struct spinlock smp_lock = {0};

void syscall_entry(void);

static size_t extended_context_size = 512;
static bool using_xsave = false;

static void smp_cpu_init(struct limine_mp_info *mp_info) {
	cli();

	virt_load_directory(kernel_address_space.directory_base);

	spinlock_acquire(&smp_lock);

	struct prcb *prcb_local = (void *)mp_info->extra_argument;
	kprintf("smp: Hello I am processor %u\r\n", prcb_local->processor_id);

	prcb_local->gdt_ptr.limit = sizeof(struct gdtr) - 1;
	prcb_local->gdt_ptr.ptr = (uint64_t)&prcb_local->gdt;

	gdt_load(&prcb_local->gdt_ptr);
	idt_reload();

	lapic_init(prcb_local->lapic_id);

	prcb_local->idle_thread = thread_new_idle();

	uint64_t cr0 = 0;
	cr0 = read_cr("0");
	cr0 &= ~CR0_EM;
	cr0 |= CR0_MP | CR0_WP;
	write_cr("0", cr0);

	uint64_t cr4 = 0;
	cr4 = read_cr("4");
	cr4 |= CR4_OSFXSR | CR4_OSXMMEXCPT;
	write_cr("4", cr4);

	uint32_t a = 0, b = 0, c = 0, d = 0;

	if (cpuid(7, 0, &a, &b, &c, &d)) {
		cr4 = read_cr("4");

		// Not enabling SMAP since there are places where we intentionally read
		// and write to userspace pointers directly (After validating of
		// course).

		// TODO: virt_user_copy_(to/from) helper functions where we temporarily
		// disable SMAP?

		if (b & CPUID_7B_SMEP) {
			cr4 |= CR4_SMEP;
		}

		if (c & CPUID_7C_UMIP) {
			cr4 |= CR4_UMIP;
		}

		if (b & CPUID_7B_FSGSBASE) {
			cr4 |= CR4_FSGSBASE;
		}

		write_cr("4", cr4);
	}

	if (cpuid(1, 0, &a, &b, &c, &d)) {
		if (c & CPUID_1C_XSAVE) {
			cr4 = read_cr("4");
			cr4 |= CR4_OSXSAVE;
			write_cr("4", cr4);

			uint64_t xcr0 = XCR0_X87 | XCR0_SSE;

			if (c & CPUID_1C_AVX) {
				xcr0 |= XCR0_AVX;
			}

			cpuid(7, 0, &a, &b, &c, &d);
			if (b & CPUID_7B_AVX512F) {
				xcr0 |= XCR0_AXV512_OPMASK | XCR0_AVX512_ZMM_HI256 |
						XCR0_AVX512_HI16_ZMM;
			}

			wrxcr(0, xcr0);

			cpuid(13, 0, &a, &b, &c, &d);

			if (prcb_local->lapic_id == mp_request.response->bsp_lapic_id) {
				extended_context_size = c;
				using_xsave = true;
				kprintf(
					"smp: Using xsave to store and restore extended state\r\n");
			} else if (using_xsave && c != extended_context_size) {
				PANIC("Unsupported multiple processor configuration");
			}
		}
	}

	uint64_t user_base = GDT_USER_CODE - 16;
	uint64_t kernel_base = GDT_KERNEL_CODE;

	uint64_t star = (user_base << 48) | (kernel_base << 32);

	wrmsr(MSR_EFER, rdmsr(MSR_EFER) | MSR_EFER_SCE);
	wrmsr(MSR_STAR, star);
	wrmsr(MSR_LSTAR, (uintptr_t)syscall_entry);
	wrmsr(MSR_SFMASK, (uint32_t)~RFLAGS_BRKI);

	wrmsr(MSR_GS_BASE, (uint64_t)prcb_local);
	wrmsr(MSR_KERNEL_GS_BASE, 0);

	__atomic_add_fetch(&processor_count, 1, __ATOMIC_RELEASE);

	spinlock_release(&smp_lock);

	if (prcb_local->lapic_id != mp_request.response->bsp_lapic_id) {
		sti();
		for (;;) {
			halt();
		}
	}
}

void smp_init(void) {
	processors =
		kmalloc(sizeof(struct prcb) * mp_request.response->cpu_count, 'BCRP');

	if (processors == NULL) {
		PANIC("Failed to allocate processors array!\r\n");
	}

	memzero(processors, sizeof(struct prcb) * mp_request.response->cpu_count);

	for (size_t i = 0; i < mp_request.response->cpu_count; i++) {
		struct limine_mp_info *cpu = mp_request.response->cpus[i];
		struct prcb *processor = &processors[i];

		processor->this = processor;

		processor->processor_id = i;
		processor->lapic_id = cpu->lapic_id;

		// Kernel code
		processor->gdt.entries[1].access = 0b10011010;
		processor->gdt.entries[1].granularity = 0b00100000;

		// Kernel data
		processor->gdt.entries[2].access = 0b10010010;

		// User data
		processor->gdt.entries[3].access = 0b11110010;

		// User code
		processor->gdt.entries[4].access = 0b11111010;
		processor->gdt.entries[4].granularity = 0b00100000;

		processor->tss.rsp0 = (uint64_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS') +
							  PROCESSOR_STACK_SIZE;
		processor->tss.ist1 = (uint64_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS') +
							  PROCESSOR_STACK_SIZE;
		processor->tss.ist2 = (uint64_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS') +
							  PROCESSOR_STACK_SIZE;
		processor->tss.ist3 = (uint64_t)kmalloc(PROCESSOR_STACK_SIZE, 'KATS') +
							  PROCESSOR_STACK_SIZE;
		processor->tss.iomap_base = sizeof(struct tss);

		processor->gdt.tss.length = sizeof(struct tss);
		processor->gdt.tss.flags1 = 0b10001001;
		processor->gdt.tss.base_low = (uint16_t)((uintptr_t)&processor->tss);
		processor->gdt.tss.base_mid =
			(uint8_t)((uintptr_t)&processor->tss >> 16);
		processor->gdt.tss.base_hi =
			(uint8_t)((uintptr_t)&processor->tss >> 24);
		processor->gdt.tss.base_upper32 =
			(uint32_t)((uintptr_t)&processor->tss >> 32);

		cpu->extra_argument = (uint64_t)processor;

		if (cpu->lapic_id == mp_request.response->bsp_lapic_id) {
			smp_cpu_init(cpu);
		} else {
			cpu->goto_address = smp_cpu_init;
		}
	}

	while (__atomic_load_n(&processor_count, __ATOMIC_ACQUIRE) !=
		   mp_request.response->cpu_count) {
		pause();
	}

	kprintf("smp: The system has %u processors installed\r\n", processor_count);
}

size_t prcb_query_processor_count(void) {
	return processor_count;
}

struct prcb *prcb_query_processor_by_id(size_t processor_id) {
	if (processor_id < processor_count) {
		return &processors[processor_id];
	}
	return NULL;
}

struct prcb *prcb_query_current_processor(void) {
	if (int_state()) {
		PANIC("Calling prcb_query_current_processor with interrupts enabled is "
			  "a bug!");
	}

	if (processor_count == 0) {
		return NULL;
	}

	struct prcb *cpu = NULL;
	asm volatile("mov %0, qword ptr gs:[0]" : "=r"(cpu) : : "memory");
	return cpu;
}

struct thread *sched_get_running_thread(void) {
	struct thread *thrd = NULL;
	asm volatile("mov %0, qword ptr gs:[%c1]"
				 : "=r"(thrd)
				 : "i"(__builtin_offsetof(struct prcb, running_thread))
				 : "memory");
	return thrd;
}

extern uint8_t nmi_state;

void smp_halt_others(void) {
	if (processor_count == 0) {
		return;
	}

	nmi_state |= (1 << 0);
	uint64_t icr = LAPIC_ICR_DELIVERY_NMI | LAPIC_ICR_SHORTHAND_ALL_EXCL;

	lapic_write(LAPIC_REG_ICR_HI, icr >> 32);
	lapic_write(LAPIC_REG_ICR_LO, icr);
}

void sched_arch_request_yield(void) {
	uint32_t lapic_id = 0;
	asm volatile("mov %0, dword ptr gs:[%c1]"
				 : "=r"(lapic_id)
				 : "i"(__builtin_offsetof(struct prcb, lapic_id))
				 : "memory");
	apic_send_ipi(lapic_id, 32);
}

int thread_setup_extended_context(struct thread *thrd) {
	thrd->extended_context_size = extended_context_size;
	thrd->extended_context = kaalloc(thrd->extended_context_size, 64, 'XTCE');
	if (thrd->extended_context == NULL) {
		return -ENOMEM;
	}

	memzero(thrd->extended_context, thrd->extended_context_size);

	*(uint16_t *)(thrd->extended_context + FPU_FCW_OFFSET) = FPU_DEFAULT_FCW;
	*(uint32_t *)(thrd->extended_context + FPU_MXCSR_OFFSET) =
		FPU_DEFAULT_MXCSR;

	return 0;
}

void thread_save_extended_context(struct thread *thrd) {
	if (thrd->extended_context == NULL) {
		return;
	}
	return using_xsave ? xsave(thrd->extended_context)
					   : fxsave(thrd->extended_context);
}

void thread_restore_extended_context(struct thread *thrd) {
	if (thrd->extended_context == NULL) {
		return;
	}
	return using_xsave ? xrstor(thrd->extended_context)
					   : fxrstor(thrd->extended_context);
}

void thread_destroy_extended_context(struct thread *thrd) {
	if (thrd->extended_context == NULL) {
		return;
	}
	kafree(thrd->extended_context, 64, 'XTCE');
}
