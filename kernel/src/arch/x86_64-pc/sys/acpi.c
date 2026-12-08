#include <debug/debug.h>
#include <klibc/mem.h>
#include <limine.h>
#include <mm/virt.h>
#include <stdbool.h>
#include <sys/acpi.h>
#include <sys/apic.h>
#include <sys/hpet.h>

bool use_xsdt = false;
struct rsdt *rsdt = NULL;
uint8_t revision;

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_rsdp_request rsdp_request = {
	.id = LIMINE_RSDP_REQUEST_ID, .revision = 0};

void acpi_init(void) {
	acpi_xsdp_t *rsdp = rsdp_request.response->address;
	kprintf("acpi: Revision: %u\r\n", rsdp->revision);
	revision = rsdp->revision;
	if (rsdp->revision >= 2 && rsdp->xsdt) {
		use_xsdt = true;
		rsdt = virt_phys_to_virt(rsdp->xsdt);
		kprintf("acpi: Using XSDT at %p\r\n", (uintptr_t)rsdt);
	} else {
		use_xsdt = false;
		rsdt = virt_phys_to_virt(rsdp->rsdt);
		kprintf("acpi: Using RSDT at %p\r\n", (uintptr_t)rsdt);
	}

	hpet_init();
	apic_init();
}

// Following function based on
// https://github.com/managarm/lai/blob/master/helpers/pc-bios.c's function
// lai_bios_calc_checksum()
static uint8_t acpi_checksum(void *ptr, size_t size) {
	uint8_t sum = 0, *_ptr = ptr;
	for (size_t i = 0; i < size; i++)
		sum += _ptr[i];
	return sum;
}

void *acpi_find_sdt(const char *signature, int index) {
	int cnt = 0;

	const size_t entries =
		(rsdt->header.length - sizeof(acpi_header_t)) / (use_xsdt ? 8 : 4);

	for (size_t i = 0; i < entries; i++) {
		acpi_header_t *ptr = NULL;

		if (use_xsdt) {
			ptr =
				(acpi_header_t *)((uintptr_t)((uint64_t *)rsdt->ptrs_start)[i]);
		} else {
			ptr =
				(acpi_header_t *)((uintptr_t)((uint32_t *)rsdt->ptrs_start)[i]);
		}

		ptr = (acpi_header_t *)virt_phys_to_virt((uint64_t)ptr);

		if (!memcmp(ptr->signature, signature, 4) &&
			!acpi_checksum(ptr, ptr->length) && cnt++ == index) {
			return (void *)ptr;
		}
	}

	return NULL;
}
