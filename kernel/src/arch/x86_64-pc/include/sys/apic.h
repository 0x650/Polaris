#ifndef APIC_H
#define APIC_H

#include <stddef.h>
#include <stdint.h>
#include <sys/acpi.h>

struct madt {
	acpi_header_t sdt;
	uint32_t local_controller_addr;
	uint32_t flags;
	char madt_entries_begin[];
} __attribute__((packed));

struct madt_header {
	uint8_t type;
	uint8_t length;
} __attribute__((packed));

struct madt_lapic {
	struct madt_header madt_header;
	uint8_t processor_id;
	uint8_t apic_id;
	uint32_t flags;
} __attribute__((packed));

struct madt_ioapic {
	struct madt_header madt_header;
	uint8_t apic_id;
	uint8_t reserved;
	uint32_t addr;
	uint32_t gsib;
} __attribute__((packed));

struct madt_iso {
	struct madt_header madt_header;
	uint8_t bus_source;
	uint8_t irq_source;
	uint32_t gsi;
	uint16_t flags;
} __attribute__((packed));

struct madt_nmi {
	struct madt_header madt_header;
	uint8_t processor;
	uint16_t flags;
	uint8_t lint;
} __attribute__((packed));

#define LAPIC_PHYSICAL_BASE 0xFEE00000
#define X2APIC_MSR_BASE 0x800
#define X2APIC_MSR_ICR 0x830

#define LAPIC_REG_ID 0x020
#define LAPIC_REG_TPR 0x080
#define LAPIC_REG_EOI 0x0B0
#define LAPIC_REG_LDR 0x0D0
#define LAPIC_REG_DFR 0x0E0
#define LAPIC_REG_SIVR 0x0F0
#define LAPIC_REG_ICR_LO 0x300
#define LAPIC_REG_ICR_HI 0x310
#define LAPIC_REG_LVT_TIMER 0x320
#define LAPIC_REG_LVT_LINT0 0x350
#define LAPIC_REG_LVT_LINT1 0x360
#define LAPIC_REG_TIMER_ICR 0x380
#define LAPIC_REG_TIMER_CCR 0x390
#define LAPIC_REG_TIMER_DCR 0x3E0

#define LAPIC_ID_SHIFT 24
#define LAPIC_SIVR_ENABLE 0x100
#define LAPIC_DFR_FLAT_MODEL 0xF0000000

#define LAPIC_LVT_DELIVERY_NMI 0x400	  // Delivery Mode = NMI (100b)
#define LAPIC_LVT_POLARITY_LOW (1 << 13)  // Active low
#define LAPIC_LVT_TRIGGER_LEVEL (1 << 15) // Level triggered
#define LAPIC_LVT_MASKED 0x10000		  // Bit 16: Interrupt masked

#define LAPIC_TIMER_MODE_PERIODIC 0x20000
#define LAPIC_TIMER_DIV_16 3
#define LAPIC_TIMER_MAX_COUNT 0xFFFFFFFF
#define LAPIC_TIMER_VECTOR 32
#define LAPIC_NMI_VECTOR 2

#define LAPIC_ICR_SHORTHAND_ALL_INCL (2 << 18) // Broadcast: all including self
#define LAPIC_ICR_SHORTHAND_ALL_EXCL (3 << 18) // Broadcast: all excluding self

#define LAPIC_ICR_DELIVERY_NMI (0b100ULL << 8)

#define IOAPIC_IOREGSEL_OFFSET 0x00 // Register select offset
#define IOAPIC_IOWIN_OFFSET 0x10	// Register window offset (16)
#define IOAPIC_REG_MASK 0xFF

#define IOAPIC_REG_ID 0x00
#define IOAPIC_REG_VER 0x01
#define IOAPIC_REG_REDTBL_BASE 0x10

#define IOAPIC_VER_MAX_REDIR_MASK 0xFF0000
#define IOAPIC_VER_MAX_REDIR_SHIFT 16

#define IOAPIC_REDTBL_DEST_MASK 0xFF000000
#define IOAPIC_REDTBL_DEST_SHIFT 24
#define IOAPIC_REDTBL_VECTOR_MASK 0xFF
#define IOAPIC_REDTBL_DELIVERY_MASK 0x700	 // Bits 10:8 (0 = Fixed)
#define IOAPIC_REDTBL_DEST_LOGICAL (1 << 11) // 0 = Physical, 1 = Logical
#define IOAPIC_REDTBL_POLARITY_LOW (1 << 13)
#define IOAPIC_REDTBL_TRIGGER_LEVEL (1 << 15)
#define IOAPIC_REDTBL_MASKED (1 << 16)

#define MADT_FLAG_PCAT_COMPAT (1 << 0)
#define MADT_NMI_ALL_PROCESSORS 0xFF

#define MADT_INTI_POLARITY_LOW (1 << 1)
#define MADT_INTI_TRIGGER_LEVEL (1 << 3)

#define MADT_ENTRY_LAPIC 0
#define MADT_ENTRY_IOAPIC 1
#define MADT_ENTRY_ISO 2
#define MADT_ENTRY_LAPIC_NMI 4

#define PIC1_COMMAND 0x20
#define PIC1_DATA 0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA 0xA1

#define PIC_ICW1_INIT_ICW4 0x11
#define PIC1_VECTOR_OFFSET 0x20
#define PIC2_VECTOR_OFFSET 0x28
#define PIC1_ICW3_SLAVE_IRQ2 4
#define PIC2_ICW3_CASCADE_ID 2
#define PIC_ICW4_8086 1
#define PIC_MASK_ALL 0xFF

void apic_eoi(void);
void apic_init(void);
void apic_send_ipi(uint32_t lapic_id, uint32_t flags);
void ioapic_redirect_irq(uint32_t irq, uint8_t vect);
uint32_t lapic_read(uint32_t reg);
void lapic_write(uint32_t reg, uint32_t value);
uint8_t lapic_get_id(void);
void lapic_init(uint8_t processor_id);

#endif
