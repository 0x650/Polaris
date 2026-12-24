#include <asm/asm.h>
#include <debug/debug.h>
#include <io/ports.h>
#include <mm/virt.h>
#include <sys/acpi.h>
#include <sys/apic.h>
#include <sys/hpet.h>
#include <sys/isr.h>
#include <sys/prcb.h>
#include <x86.h>

static uintptr_t lapic_addr = LAPIC_PHYSICAL_BASE;
static bool x2apic = false;

static struct madt *madt = NULL;

static struct madt_lapic *lapics[256] = {0};
static struct madt_ioapic *ioapics[256] = {0};
static struct madt_iso *isos[256] = {0};
static struct madt_nmi *nmis[256] = {0};

static size_t lapic_count = 0;
static size_t ioapic_count = 0;
static size_t isos_count = 0;
static size_t nmis_count = 0;

// Converts xAPIC MMIO offset into x2APIC MSR
static inline uint32_t reg_to_x2apic(uint32_t reg) {
	uint32_t x2apic_reg = 0;
	// MSR 831H is reserved; read/write operations cause general-protection
	// exceptions. The contents of the APIC register at MMIO offset 310H are
	// accessible in x2APIC mode through the MSR at address 830H
	// -- Intel SDM Volume 3A 10.12.1.2 Note 4
	if (reg == LAPIC_REG_ICR_HI) {
		x2apic_reg = LAPIC_REG_ICR_LO >> 4;
	} else {
		x2apic_reg = reg >> 4;
	}
	return x2apic_reg + X2APIC_MSR_BASE;
}

uint32_t lapic_read(uint32_t reg) {
	if (x2apic) {
		return rdmsr(reg_to_x2apic(reg));
	}
	return (
		*(volatile uint32_t *)((uintptr_t)virt_phys_to_virt(lapic_addr) + reg));
}

void lapic_write(uint32_t reg, uint32_t value) {
	if (x2apic) {
		wrmsr(reg_to_x2apic(reg), value);
	} else {
		(*(volatile uint32_t *)((uintptr_t)virt_phys_to_virt(lapic_addr) +
								reg)) = value;
	}
}

static void lapic_set_nmi(uint8_t vec, uint8_t current_processor_id,
						  uint8_t processor_id, uint16_t flags, uint8_t lint) {
	// A value of 0xFF means all the processors
	if (processor_id != MADT_NMI_ALL_PROCESSORS) {
		if (current_processor_id != processor_id) {
			return;
		}
	}

	// Set to raise in vector number "vec" and set NMI flag
	uint32_t nmi = LAPIC_LVT_DELIVERY_NMI | vec;

	// Set to active low if needed
	if (flags & MADT_INTI_POLARITY_LOW) {
		nmi |= LAPIC_LVT_POLARITY_LOW;
	}

	// Set to level triggered if needed
	if (flags & MADT_INTI_TRIGGER_LEVEL) {
		nmi |= LAPIC_LVT_TRIGGER_LEVEL;
	}

	// Use the proper LINT register
	if (lint == 0) {
		lapic_write(LAPIC_REG_LVT_LINT0, nmi);
	} else if (lint == 1) {
		lapic_write(LAPIC_REG_LVT_LINT1, nmi);
	}
}

uint8_t lapic_get_id(void) {
	return (uint8_t)(lapic_read(LAPIC_REG_ID) >> LAPIC_ID_SHIFT);
}

void lapic_init(uint8_t processor_id) {
	kprintf("lapic: Setting up LAPIC on Processor %u\r\n", processor_id);
	uint64_t apic_msr = rdmsr(0x1B);
	// Set APIC enable flag
	apic_msr |= (1 << 11);
	uint32_t a = 0, b = 0, c = 0, d = 0;
	if (cpuid(1, 0, &a, &b, &c, &d)) {
		if (c & CPUID_1C_X2APIC) {
			x2apic = true;
			// Set x2APIC flag if support is detected
			apic_msr |= (1 << 10);
		}
	}
	wrmsr(0x1B, apic_msr);

	// Initialize local APIC
	lapic_write(LAPIC_REG_TPR, 0);
	lapic_write(LAPIC_REG_SIVR, lapic_read(LAPIC_REG_SIVR) | LAPIC_SIVR_ENABLE);
	if (!x2apic) {
		lapic_write(LAPIC_REG_DFR, LAPIC_DFR_FLAT_MODEL);
		lapic_write(LAPIC_REG_LDR, lapic_read(LAPIC_REG_ID));
	}

	// Set NMIs according to the MADT
	for (size_t i = 0; i < nmis_count; i++) {
		struct madt_nmi *nmi = nmis[i];
		lapic_set_nmi(LAPIC_NMI_VECTOR, processor_id, nmi->processor,
					  nmi->flags, nmi->lint);
	}

	lapic_write(LAPIC_REG_TIMER_DCR, LAPIC_TIMER_DIV_16);
	lapic_write(LAPIC_REG_TIMER_ICR, LAPIC_TIMER_MAX_COUNT);

	hpet_sleep(1000 * 10);

	lapic_write(LAPIC_REG_LVT_TIMER, LAPIC_LVT_MASKED);

	uint64_t ticks_in_10ms =
		LAPIC_TIMER_MAX_COUNT - lapic_read(LAPIC_REG_TIMER_CCR);

	lapic_write(LAPIC_REG_TIMER_DCR, LAPIC_TIMER_DIV_16);
	lapic_write(LAPIC_REG_TIMER_ICR, ticks_in_10ms / 10);
	lapic_write(LAPIC_REG_LVT_TIMER,
				LAPIC_TIMER_VECTOR | LAPIC_TIMER_MODE_PERIODIC);
}

static uint32_t ioapic_read(uintptr_t ioapic_address, size_t reg) {
	*(volatile uint32_t *)((uintptr_t)virt_phys_to_virt(ioapic_address) +
						   IOAPIC_IOREGSEL_OFFSET) = (reg & IOAPIC_REG_MASK);
	return *(volatile uint32_t *)((uintptr_t)virt_phys_to_virt(ioapic_address) +
								  IOAPIC_IOWIN_OFFSET);
}

static void ioapic_write(uintptr_t ioapic_address, size_t reg, uint32_t data) {
	*(volatile uint32_t *)((uintptr_t)virt_phys_to_virt(ioapic_address) +
						   IOAPIC_IOREGSEL_OFFSET) = (reg & IOAPIC_REG_MASK);
	*(volatile uint32_t *)((uintptr_t)virt_phys_to_virt(ioapic_address) +
						   IOAPIC_IOWIN_OFFSET) = data;
}

static uint32_t get_gsi_count(uintptr_t ioapic_address) {
	return (ioapic_read(ioapic_address, IOAPIC_REG_VER) &
			IOAPIC_VER_MAX_REDIR_MASK) >>
		   IOAPIC_VER_MAX_REDIR_SHIFT;
}

static struct madt_ioapic *get_ioapic_by_gsi(uint32_t gsi) {
	// Search through every I/O APIC to find its GSI
	for (size_t i = 0; i < ioapic_count; i++) {
		struct madt_ioapic *ioapic = ioapics[i];
		if (ioapic->gsib <= gsi &&
			ioapic->gsib + get_gsi_count(ioapic->addr) > gsi) {
			return ioapic;
		}
	}

	// Return NULL if none was found
	return NULL;
}

void ioapic_redirect_gsi(uint32_t gsi, uint8_t vec, uint16_t flags) {
	// Get I/O APIC address of the GSI
	size_t io_apic = get_ioapic_by_gsi(gsi)->addr;

	uint32_t low_index =
		IOAPIC_REG_REDTBL_BASE + (gsi - get_ioapic_by_gsi(gsi)->gsib) * 2;
	uint32_t high_index = low_index + 1;

	uint32_t high = ioapic_read(io_apic, high_index);

	// Set APIC ID
	high &= ~IOAPIC_REDTBL_DEST_MASK;
	high |= ioapic_read(io_apic, IOAPIC_REG_ID) << IOAPIC_REDTBL_DEST_SHIFT;
	ioapic_write(io_apic, high_index, high);

	uint32_t low = ioapic_read(io_apic, low_index);

	// Unmask the IRQ
	low &= ~IOAPIC_REDTBL_MASKED;

	// Set to physical delivery mode
	low &= ~IOAPIC_REDTBL_DEST_LOGICAL;

	// Set to fixed delivery mode
	low &= ~IOAPIC_REDTBL_DELIVERY_MASK;

	// Set delivery vector
	low &= ~IOAPIC_REDTBL_VECTOR_MASK;
	low |= vec;

	// Active high(0) or low(1)
	if (flags & MADT_INTI_POLARITY_LOW) {
		low |= IOAPIC_REDTBL_POLARITY_LOW;
	}

	// Edge(0) or level(1) triggered
	if (flags & MADT_INTI_TRIGGER_LEVEL) {
		low |= IOAPIC_REDTBL_TRIGGER_LEVEL;
	}

	ioapic_write(io_apic, low_index, low);
}

[[gnu::used, gnu::retain]]
void ioapic_redirect_irq(uint32_t irq, uint8_t vect) {
	// Use ISO table to find flags and interrupt overrides
	for (size_t i = 0; i < isos_count; i++) {
		if (isos[i]->irq_source == irq) {
			ioapic_redirect_gsi(isos[i]->gsi, vect, isos[i]->flags);
			return;
		}
	}

	ioapic_redirect_gsi(irq, vect, 0);
}

void apic_send_ipi(uint32_t lapic_id, uint32_t flags) {
	if (x2apic) {
		// Write MSR directly, because lapic_write receives a 32-bit argument
		// Whilst in x2APIC, 0x830 is a 64-bit register
		wrmsr(X2APIC_MSR_ICR, ((uint64_t)lapic_id << 32) | flags);
	} else {
		lapic_write(LAPIC_REG_ICR_HI, (lapic_id << LAPIC_ID_SHIFT));
		lapic_write(LAPIC_REG_ICR_LO, flags);
	}
}

void apic_broadcast_ipi(uint32_t vector, bool include_me) {
	if (!include_me) {
		return apic_send_ipi(0, LAPIC_ICR_SHORTHAND_ALL_EXCL | vector);
	}
	return apic_send_ipi(0, LAPIC_ICR_SHORTHAND_ALL_INCL | vector);
}

static void pic_disable(void) {
	outb(PIC2_DATA, PIC_MASK_ALL);
	outb(PIC1_DATA, PIC_MASK_ALL);
}

void pic_init(void) {
	// There isn't any PIC
	if (!(madt->flags & MADT_FLAG_PCAT_COMPAT)) {
		return;
	}
	// Remap the PIC
	outb(PIC1_COMMAND, PIC_ICW1_INIT_ICW4);
	outb(PIC2_COMMAND, PIC_ICW1_INIT_ICW4);
	outb(PIC1_DATA, PIC1_VECTOR_OFFSET);
	outb(PIC2_DATA, PIC2_VECTOR_OFFSET);
	outb(PIC1_DATA, PIC1_ICW3_SLAVE_IRQ2);
	outb(PIC2_DATA, PIC2_ICW3_CASCADE_ID);
	outb(PIC1_DATA, PIC_ICW4_8086);
	outb(PIC2_DATA, PIC_ICW4_8086);
	outb(PIC1_DATA, 0);
	outb(PIC2_DATA, 0);

	pic_disable();
}

void apic_eoi(void) {
	// Writing any other value different than 0 may cause a #GP exception
	lapic_write(LAPIC_REG_EOI, 0);
}

void timer_tick_handler(registers_t *r);

void apic_init(void) {
	madt = acpi_find_sdt("APIC", 0);
	if (!madt)
		PANIC("Failed to find MADT table!");

	kprintf("madt: MADT at %p\r\n", madt);

	for (uint8_t *madt_ptr = (uint8_t *)madt->madt_entries_begin;
		 (uintptr_t)madt_ptr < (uintptr_t)madt + madt->sdt.length;
		 madt_ptr += *(madt_ptr + 1)) {
		switch (*(madt_ptr)) {
			case MADT_ENTRY_LAPIC:
				// Processor local APIC
				kprintf("madt: Got local APIC 0x%x\r\n", lapic_count);
				lapics[lapic_count++] = (void *)madt_ptr;
				break;
			case MADT_ENTRY_IOAPIC:
				// I/O APIC
				kprintf("madt: Got IO APIC 0x%x\r\n", ioapic_count);
				ioapics[ioapic_count++] = (void *)madt_ptr;
				break;
			case MADT_ENTRY_ISO:
				// Interrupt source override
				kprintf("madt: Got ISO 0x%x\r\n", isos_count);
				isos[isos_count++] = (void *)madt_ptr;
				break;
			case MADT_ENTRY_LAPIC_NMI:
				// NMI
				kprintf("madt: Got NMI 0x%x\r\n", nmis_count);
				nmis[nmis_count++] = (void *)madt_ptr;
				break;
			default:
				break;
		}
	}

	pic_init();

	isr_register_handler(32, timer_tick_handler);
}
