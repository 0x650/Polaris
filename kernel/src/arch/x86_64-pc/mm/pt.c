#include <klibc/mem.h>
#include <limine.h>
#include <mm/phys.h>
#include <mm/virt.h>

extern struct address_space kernel_address_space;
bool mm_x86_64_is_level_5_supported = false;

static uint64_t *get_next_level(uint64_t *top_level, size_t idx,
								bool allocate) {
	if (PT_IS_TABLE(top_level[idx])) {
		return virt_phys_to_virt(PTE_ADDR(top_level[idx]));
	}

	if (!allocate) {
		return NULL;
	}

	uint64_t next_level = phys_alloc(PAGE_USAGE_PT);
	if (next_level == 0) {
		return NULL;
	}
	memzero(virt_phys_to_virt(next_level), PAGE_SIZE);
	top_level[idx] = next_level | PT_TABLE_FLAGS;

	return virt_phys_to_virt(next_level);
}

uint64_t virt_new_directory_base(void) {
	bool zeroed = false;
	uint64_t directory_base = phys_alloc_zeroed(PAGE_USAGE_PT, &zeroed);
	if (directory_base == 0) {
		return 0;
	}

	if (!zeroed) {
		memzero(virt_phys_to_virt(directory_base), PAGE_SIZE);
	}

	return directory_base;
}

void virt_setup_directory(uint64_t directory_base) {
	memzero(virt_phys_to_virt(directory_base), PAGE_SIZE);

	if (directory_base == kernel_address_space.directory_base) {
		for (uint64_t p = 256; p < 512; p++)
			get_next_level((uint64_t *)virt_phys_to_virt(
							   kernel_address_space.directory_base),
						   p, true);
		return;
	}

	uint64_t *to = virt_phys_to_virt(directory_base);
	uint64_t *from = virt_phys_to_virt(kernel_address_space.directory_base);
	for (size_t i = 256; i < 512; i++) {
		to[i] = from[i];
	}
}

void virt_load_directory(uint64_t directory_base) {
	asm volatile("mov cr3, %0" : : "r"((void *)(directory_base)) : "memory");
}

uint64_t virt_get_directory(void) {
	uint64_t directory_base = 0;
	asm volatile("mov %0, cr3" : : "r"((void *)(directory_base)) : "memory");
	return directory_base;
}

bool virt_map_page(uint64_t directory_base, uint64_t virt_addr,
				   uint64_t phys_addr, uint64_t flags, bool large) {
	// Calculate the indices in the various tables using the virtual address
	size_t pml5_entry = (virt_addr & ((uint64_t)0x1FF << 48)) >> 48;
	size_t pml4_entry = (virt_addr & ((uint64_t)0x1FF << 39)) >> 39;
	size_t pml3_entry = (virt_addr & ((uint64_t)0x1FF << 30)) >> 30;
	size_t pml2_entry = (virt_addr & ((uint64_t)0x1FF << 21)) >> 21;
	size_t pml1_entry = (virt_addr & ((uint64_t)0x1FF << 12)) >> 12;

	uint64_t *pml5, *pml4, *pml3, *pml2, *pml1;

	if (mm_x86_64_is_level_5_supported) {
		pml5 = virt_phys_to_virt(directory_base);
		goto level5;
	} else {
		pml4 = virt_phys_to_virt(directory_base);
		goto level4;
	}

level5:
	pml4 = get_next_level(pml5, pml5_entry, true);
	if (pml4 == NULL) {
		goto die;
	}
level4:
	pml3 = get_next_level(pml4, pml4_entry, true);
	if (pml3 == NULL) {
		goto die;
	}

	pml2 = get_next_level(pml3, pml3_entry, true);
	if (pml2 == NULL) {
		goto die;
	}

	if (large) {
		pml2[pml2_entry] = phys_addr | flags | PT_FLAG_LARGE;
		return true;
	}

	pml1 = get_next_level(pml2, pml2_entry, true);
	if (pml1 == NULL) {
	die:
		return false;
	}

	pml1[pml1_entry] = phys_addr | flags;
	return true;
}

bool virt_remap_page(uint64_t directory_base, uintptr_t virt, uint64_t flags) {
	size_t pml5_entry = (virt & ((uint64_t)0x1FF << 48)) >> 48;
	size_t pml4_entry = (virt & ((uint64_t)0x1FF << 39)) >> 39;
	size_t pml3_entry = (virt & ((uint64_t)0x1FF << 30)) >> 30;
	size_t pml2_entry = (virt & ((uint64_t)0x1FF << 21)) >> 21;
	size_t pml1_entry = (virt & ((uint64_t)0x1FF << 12)) >> 12;

	uint64_t *pml5, *pml4, *pml3, *pml2, *pml1;

	if (mm_x86_64_is_level_5_supported) {
		pml5 = virt_phys_to_virt(directory_base);
		goto level5;
	} else {
		pml4 = virt_phys_to_virt(directory_base);
		goto level4;
	}

level5:
	pml4 = get_next_level(pml5, pml5_entry, false);
	if (pml4 == NULL) {
		goto die;
	}
level4:
	pml3 = get_next_level(pml4, pml4_entry, false);
	if (pml3 == NULL) {
		goto die;
	}

	pml2 = get_next_level(pml3, pml3_entry, false);
	if (pml2 == NULL) {
		goto die;
	}

	pml1 = get_next_level(pml2, pml2_entry, false);
	if (pml1 == NULL) {
		goto die;
	}

	if ((pml1[pml1_entry] & 1) == 0) {
	die:
		return false;
	}

	pml1[pml1_entry] = (((pml1[pml1_entry]) & 0xffffffffff000)) | flags;

	asm volatile("invlpg [%0]" : : "r"(virt) : "memory");
	return true;
}

bool virt_unmap_page(uint64_t directory_base, uintptr_t virt) {
	size_t pml5_entry = (virt & ((uint64_t)0x1FF << 48)) >> 48;
	size_t pml4_entry = (virt & ((uint64_t)0x1FF << 39)) >> 39;
	size_t pml3_entry = (virt & ((uint64_t)0x1FF << 30)) >> 30;
	size_t pml2_entry = (virt & ((uint64_t)0x1FF << 21)) >> 21;
	size_t pml1_entry = (virt & ((uint64_t)0x1FF << 12)) >> 12;

	uint64_t *pml5, *pml4, *pml3, *pml2, *pml1;

	if (mm_x86_64_is_level_5_supported) {
		pml5 = virt_phys_to_virt(directory_base);
		goto level5;
	} else {
		pml4 = virt_phys_to_virt(directory_base);
		goto level4;
	}

level5:
	pml4 = get_next_level(pml5, pml5_entry, false);
	if (pml4 == NULL) {
		goto die;
	}
level4:
	pml3 = get_next_level(pml4, pml4_entry, false);
	if (pml3 == NULL) {
		goto die;
	}

	pml2 = get_next_level(pml3, pml3_entry, false);
	if (pml2 == NULL) {
		goto die;
	}

	pml1 = get_next_level(pml2, pml2_entry, false);
	if (pml1 == NULL) {
		goto die;
	}

	if ((pml1[pml1_entry] & 1) == 0) {
	die:
		return false;
	}

	pml1[pml1_entry] = 0;

	asm volatile("invlpg [%0]" : : "r"(virt) : "memory");

	return true;
}
