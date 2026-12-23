#include <asm/asm.h>
#include <debug/debug.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sched/timer.h>
#include <sys/apic.h>
#include <sys/gdt.h>
#include <sys/isr.h>
#include <sys/prcb.h>
#include <x86.h>

extern bool sched_running;

void timer_tick_handler(registers_t *r) {
	if (!__atomic_load_n(&sched_running, __ATOMIC_ACQUIRE)) {
		apic_eoi();
		return;
	}

	struct prcb *current_processor = prcb_query_current_processor();
	struct thread *running_thread = sched_get_running_thread();

	timer_process_queue();

	if (running_thread != NULL) {
		if (running_thread->state != THREAD_READY) {
			running_thread->registers = *r;
			thread_save_extended_context(running_thread);
		}

		if (running_thread->state == THREAD_RUNNING) {
			running_thread->state = THREAD_READY;
		}

		switch (running_thread->state) {
			case THREAD_READY:
				sched_push_thread_to_queue(&current_processor->thread_queue,
										   running_thread);
				break;
			case THREAD_TERMINATED:
				thread_destroy(running_thread);
				running_thread = NULL;
				break;
			case THREAD_SLEEPING:
			case THREAD_WAITING:
			case THREAD_IDLE:
				break;
			default:
				PANIC("Invalid thread state %zu %d??", running_thread->tid,
					  running_thread->state);
		}
		if (running_thread != NULL)
			spinlock_release(&running_thread->lock);
	}

	running_thread =
		sched_pop_thread_from_queue(&current_processor->thread_queue);
	if (running_thread == NULL) {
		running_thread = current_processor->idle_thread;
	}

	spinlock_acquire(&running_thread->lock);

	if (running_thread != current_processor->idle_thread) {
		running_thread->state = THREAD_RUNNING;
		if (virt_get_directory() !=
			running_thread->mother_proc->addr_space->directory_base) {
			virt_load_directory(
				running_thread->mother_proc->addr_space->directory_base);
		}
	} else {
		virt_load_directory(kernel_address_space.directory_base);
	}

	current_processor->running_thread = running_thread;
	current_processor->tss.rsp0 =
		running_thread->kernel_stack_base + PROCESSOR_STACK_SIZE;
	current_processor->kernel_stack =
		running_thread->kernel_stack_base + PROCESSOR_STACK_SIZE;

	if (running_thread->thread_pointer != NULL) {
		wrmsr(MSR_FS_BASE, (uint64_t)running_thread->thread_pointer);
	}

	running_thread->last_scheduled_at = timer_get_ns();

	*r = running_thread->registers;
	thread_restore_extended_context(running_thread);

	apic_eoi();
}

void thread_setup_context(registers_t *regs, bool user, uintptr_t stack_base,
						  size_t stack_size, uintptr_t pc, uintptr_t arg) {
	regs->rip = pc;
	regs->rdi = arg;
	regs->rsp = stack_base + stack_size;

	regs->cs = user ? GDT_USER_CODE : GDT_KERNEL_CODE;
	regs->ss = user ? GDT_USER_DATA : GDT_KERNEL_DATA;

	regs->rflags = 0x202;
}

void thread_update_thread_pointer(void) {
	wrmsr(MSR_FS_BASE, (uint64_t)sched_get_running_thread()->thread_pointer);
}

void thread_restore_from_context(struct thread *thrd,
								 struct signal_frame *frame) {
	bool int_state = 0;
	if (thrd == sched_get_running_thread()) {
		int_state = int_toggle(false);
	} else {
		spinlock_acquire(&thrd->lock);
	}

	registers_t *regs = &frame->regs;

	regs->cs = GDT_USER_CODE;
	regs->ss = GDT_USER_DATA;
	regs->rflags &= (RFLAGS_USER_MASK);

	thrd->registers = *regs;
	if (thrd->state == THREAD_RUNNING || thrd->state == THREAD_READY) {
		thrd->state = THREAD_READY;
	}

	if (thrd == sched_get_running_thread()) {
		int_toggle(int_state);
		if (int_state) {
			sched_yield();
		}
	} else {
		spinlock_release(&thrd->lock);
	}
}
