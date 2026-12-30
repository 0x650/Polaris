#ifndef MMINIT_H
#define MMINIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PAGE_SIZE 4096
#define PAGE_SHIFT 12

#define PT_FLAG_PRESENT (1ULL << 0ULL)
#define PT_FLAG_WRITE (1ULL << 1ULL)
#define PT_FLAG_USER (1ULL << 2ULL)
#define PT_FLAG_LARGE (1ULL << 7ULL)
#define PT_FLAG_NX (1ULL << 63ULL)
#define PT_FLAG_NC (1ULL << 4ULL)
#define PT_FLAG_WC (1ULL << 3ULL | 1ULL << 12ULL)

#define PT_ADDR_MASK 0x0000FFFFFFFFF000ULL

#define PT_IS_TABLE(x) \
	(((x) & (PT_FLAG_PRESENT | PT_FLAG_LARGE)) == PT_FLAG_PRESENT)
#define PTE_ADDR(pte) ((pte) & PT_ADDR_MASK)

#define PT_TABLE_FLAGS (PT_FLAG_USER | PT_FLAG_WRITE | PT_FLAG_PRESENT)

extern uintptr_t mm_hhdm_offset;
extern uintptr_t mm_kernel_base;

#define MEM_PHYS_OFFSET mm_hhdm_offset
#define KERNEL_BASE mm_kernel_base

#define LARGE_PAGE_SIZE 0x200000

#define VIRT_HEAP_ALLOCATION_ADDRESS 0xFFFFFB8000000000ULL
#define VIRT_HYPER_SPACE_ADDRESS \
	((VIRT_HEAP_ALLOCATION_ADDRESS - (1ULL << 40ULL)) - (1ULL << 42ULL))
#define VIRT_DRIVER_LOAD_ADDRESS (VIRT_HYPER_SPACE_ADDRESS - (1ULL << 40ULL))

#define VIRT_USER_STACK_SIZE (1024 * 1024 * 2)
#define VIRT_USER_STACK_ADDRESS_TOP (0x00007FFFFFFFF000ULL)
#define VIRT_USER_STACK_ADDRESS \
	(VIRT_USER_STACK_ADDRESS_TOP - VIRT_USER_STACK_SIZE)

#define VIRT_USER_INITIAL_MMAP_FREE_BASE (0x0000600000000000ULL)
#define VIRT_USER_MAX_ADDRESS (VIRT_USER_STACK_ADDRESS_TOP)

#define FAULT_P (1 << 0)
#define FAULT_W (1 << 1)
#define FAULT_U (1 << 2)
#define FAULT_RSVD (1 << 3)
#define FAULT_ID (1 << 4)
#define FAULT_PK (1 << 5)
#define FAULT_SS (1 << 6)
#define FAULT_SGX (1 << 15)

static inline bool virt_should_fault_be_handled(uint64_t error_code) {
	if ((error_code & (FAULT_RSVD | FAULT_PK | FAULT_SS | FAULT_SGX)) != 0) {
		return false;
	}

	if ((error_code & FAULT_P) == 0) {
		return true;
	}

	return ((error_code & FAULT_W) != 0) && ((error_code & FAULT_ID) == 0);
}

void phys_init(void);
void virt_init(void);

#endif
