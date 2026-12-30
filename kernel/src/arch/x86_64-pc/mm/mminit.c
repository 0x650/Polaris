#include <asm/asm.h>
#include <debug/debug.h>
#include <klibc/mem.h>
#include <limine.h>
#include <mm/fault.h>
#include <mm/mminit.h>
#include <mm/phys.h>
#include <mm/virt.h>
#include <sys/isr.h>
#include <sys/mman.h>
#include <x86.h>

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_memmap_request memmap_request = {
	.id = LIMINE_MEMMAP_REQUEST_ID, .revision = 0};

[[gnu::used, gnu::section(".limine_requests")]]
volatile struct limine_hhdm_request hhdm_request = {
	.id = LIMINE_HHDM_REQUEST_ID, .revision = 0};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_executable_address_request
	executable_address_request = {.id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID,
								  .revision = 0};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_paging_mode_request paging_mode_request = {
	.id = LIMINE_PAGING_MODE_REQUEST_ID,
	.revision = 1,
	.mode = LIMINE_PAGING_MODE_X86_64_4LVL,
	.min_mode = LIMINE_PAGING_MODE_X86_64_4LVL,
	.max_mode = LIMINE_PAGING_MODE_X86_64_5LVL};

extern struct page *phys_pfn_database;

extern struct page_list phys_free_pages_list;

extern char limine_requests_start_addr[], limine_requests_end_addr[];
extern char text_start_addr[], text_end_addr[];
extern char rodata_start_addr[], rodata_end_addr[];
extern char data_start_addr[], data_end_addr[];

extern bool mm_x86_64_is_level_5_supported;
uintptr_t mm_hhdm_offset = 0;
uintptr_t mm_kernel_base = 0;

uint64_t highest_pfn = 0;

static const char *const limine_memmap_type_strings[] = {
	[LIMINE_MEMMAP_USABLE] = "Usable",
	[LIMINE_MEMMAP_RESERVED] = "Reserved",
	[LIMINE_MEMMAP_ACPI_RECLAIMABLE] = "ACPI Reclaimable",
	[LIMINE_MEMMAP_ACPI_NVS] = "ACPI NVS",
	[LIMINE_MEMMAP_BAD_MEMORY] = "Bad Memory",
	[LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE] = "Bootloader Reclaimable",
	[LIMINE_MEMMAP_EXECUTABLE_AND_MODULES] = "Executable and Modules",
	[LIMINE_MEMMAP_FRAMEBUFFER] = "Framebuffer",
	[LIMINE_MEMMAP_RESERVED_MAPPED] = "Reserved Mapped",
};

extern uint64_t mmap_value_of_range(rbtree_node_t *node);

void *virt_phys_to_virt(uint64_t phys) {
	return (void *)(phys + mm_hhdm_offset);
}

[[gnu::used, gnu::retain]]
void *virt_map_mmio(uint64_t phys, size_t size) {
	mutex_acquire(&kernel_address_space.lock);

	uint64_t base = ALIGN_DOWN(phys, PAGE_SIZE);
	uint64_t end = ALIGN_UP(phys + size, PAGE_SIZE);
	
	for (uintptr_t i = base; i < end; i += PAGE_SIZE) {
		virt_map_page(
			kernel_address_space.directory_base, mm_hhdm_offset + i, i,
			PT_FLAG_NX | PT_FLAG_NC | PT_FLAG_WRITE | PT_FLAG_PRESENT, false);
	}
	mutex_release(&kernel_address_space.lock);

	return virt_phys_to_virt(phys);
}

void phys_init(void) {
	mm_hhdm_offset = hhdm_request.response->offset;

	struct limine_memmap_response *memmap_response = memmap_request.response;

	size_t database_size = 0;
	uint64_t database_physical = 0;

	for (uint64_t i = 0; i < memmap_response->entry_count; i++) {
		if (memmap_response->entries[i]->type != LIMINE_MEMMAP_USABLE) {
			continue;
		}

		if (memmap_response->entries[i]->length < PAGE_SIZE) {
			continue;
		}

		if (memmap_response->entries[i]->base +
				memmap_response->entries[i]->length >
			highest_pfn) {
			highest_pfn = memmap_response->entries[i]->base +
						  memmap_response->entries[i]->length;
		}
	}

	highest_pfn >>= PAGE_SHIFT;

	database_size = ALIGN_UP((highest_pfn * sizeof(struct page)), PAGE_SIZE);

	for (uint64_t i = 0; i < memmap_response->entry_count; i++) {
		if (memmap_response->entries[i]->type != LIMINE_MEMMAP_USABLE) {
			continue;
		}

		if (memmap_response->entries[i]->length >= database_size) {
			database_physical = memmap_response->entries[i]->base;
			memmap_response->entries[i]->base += database_size;
			memmap_response->entries[i]->length -= database_size;
			break;
		}
	}

	phys_pfn_database = virt_phys_to_virt(database_physical);

	memzero(phys_pfn_database, database_size);

	for (uint64_t i = 0; i < memmap_response->entry_count; i++) {
		if (memmap_response->entries[i]->type != LIMINE_MEMMAP_USABLE) {
			continue;
		}

		if (memmap_response->entries[i]->length < PAGE_SIZE) {
			continue;
		}

		for (uint64_t j = 0;
			 j < ALIGN_DOWN((memmap_response->entries[i]->length), PAGE_SIZE);
			 j += PAGE_SIZE) {
			uint64_t pfn =
				(ALIGN_UP(memmap_response->entries[i]->base, PAGE_SIZE) + j) >>
				PAGE_SHIFT;
			struct page *p = &phys_pfn_database[pfn];
			p->page_frame_number = pfn;
			p->usage = PAGE_USAGE_FREE;
			llist_push_front(&phys_free_pages_list.page_list, &p->page_links);
			phys_free_pages_list.count++;
		}
	}

	kprintf("mm: The system has %lu free pages\r\n",
			phys_free_pages_list.count);
}

void virt_page_fault_handler(registers_t *r) {
	uintptr_t faulting_address = read_cr("2");

	int ret = 0;

	if (virt_should_fault_be_handled(r->errorCode)) {
		sti();

		int fault_type = FAULT_TYPE_READ;
		if ((r->errorCode & FAULT_W) != 0) {
			fault_type |= FAULT_TYPE_WRITE;
		}

		ret = fault_handle(faulting_address, fault_type);

		if (ret == 0) {
			return;
		}

		// TODO: We should check the ret value and see if it was ENOMEM in that
		// case we could kill the process for OOM or retry the fault handler
		// after invoking the OOM handler
		if ((r->cs & CPL_USER) != 0) {
			cli();
			kprintf(
				"Failed to handle user page fault at %p %s:%s:%s:%s %d!\r\n",
				faulting_address, (r->errorCode & FAULT_P) ? "P" : "NP",
				(r->errorCode & FAULT_W) ? "W" : "R",
				(r->errorCode & FAULT_ID) ? "X" : "NX",
				(r->errorCode & FAULT_U) ? "U" : "S", ret);
			return isr_handle_user_exception(r);
		}
	}

	kprintf("Register dumps\r\n"
			"RAX: %016lx RBX: %016lx RCX: %016lx RDX: %016lx\r\n"
			"RSI: %016lx RDI: %016lx RBP: %016lx RSP: %016lx\r\n"
			"R8:  %016lx R9:  %016lx R10: %016lx R11: %016lx\r\n"
			"R12: %016lx R13: %016lx R14: %016lx R15: %016lx\r\n"
			"RIP: %016lx RFLAGS: %016lx\r\n"
			"CS:  %016lx SS:     %016lx\r\n"
			"CORE: %016lx ISR: %016lx ERROR: %016lx\r\n",
			r->rax, r->rbx, r->rcx, r->rdx, r->rsi, r->rdi, r->rbp, r->rsp,
			r->r8, r->r9, r->r10, r->r11, r->r12, r->r13, r->r14, r->r15,
			r->rip, r->rflags, r->cs, r->ss, r->core, r->isrNumber,
			r->errorCode);

	panic_(__FILE__, __LINE__, r->rip, r->rbp,
		   "Page fault at %p %s:%s:%s:%s %d!", faulting_address,
		   (r->errorCode & FAULT_P) ? "P" : "NP",
		   (r->errorCode & FAULT_W) ? "W" : "R",
		   (r->errorCode & FAULT_ID) ? "X" : "NX",
		   (r->errorCode & FAULT_U) ? "U" : "S", ret);
}

void virt_init(void) {
	mm_x86_64_is_level_5_supported =
		(paging_mode_request.response->mode == LIMINE_PAGING_MODE_X86_64_5LVL);

	if (mm_x86_64_is_level_5_supported) {
		kprintf("mm: The system supports level 5 paging\r\n");
	}

	kernel_address_space.directory_base = phys_alloc(PAGE_USAGE_PT);
	if (kernel_address_space.directory_base == 0) {
		PANIC("Failed to setup kernel address space!\r\n");
	}

	virt_setup_directory(kernel_address_space.directory_base);

	for (uint64_t p = 0; p < 4096UL * 1024 * 1024; p += LARGE_PAGE_SIZE) {
		virt_map_page(kernel_address_space.directory_base, p + MEM_PHYS_OFFSET,
					  p, PT_FLAG_PRESENT | PT_FLAG_WRITE, true);
	}

	struct limine_memmap_response *memmap_response = memmap_request.response;

	kprintf("mm: Physical memory map ranges\r\n");

	for (size_t i = 0; i < memmap_response->entry_count; i++) {
		uint64_t base = memmap_response->entries[i]->base;
		uint64_t length = memmap_response->entries[i]->length;
		uint64_t top = base + length;

		kprintf("mm: %p-%p %s\r\n", base, top,
				limine_memmap_type_strings[memmap_response->entries[i]->type]);

		if (base < 0x100000000)
			base = 0x100000000;

		if (base >= top)
			continue;

		uint64_t aligned_base = ALIGN_DOWN(base, LARGE_PAGE_SIZE);
		uint64_t aligned_top = ALIGN_UP(top, LARGE_PAGE_SIZE);
		uint64_t aligned_length = aligned_top - aligned_base;

		for (uint64_t j = 0; j < aligned_length; j += LARGE_PAGE_SIZE) {
			uint64_t page = aligned_base + j;
			virt_map_page(kernel_address_space.directory_base,
						  page + MEM_PHYS_OFFSET, page,
						  PT_FLAG_PRESENT | PT_FLAG_WRITE, true);
		}
	}

	uintptr_t limine_requests_start =
				  ALIGN_DOWN((uintptr_t)limine_requests_start_addr, PAGE_SIZE),
			  text_start = ALIGN_DOWN((uintptr_t)text_start_addr, PAGE_SIZE),
			  rodata_start =
				  ALIGN_DOWN((uintptr_t)rodata_start_addr, PAGE_SIZE),
			  data_start = ALIGN_DOWN((uintptr_t)data_start_addr, PAGE_SIZE),
			  text_end = ALIGN_UP((uintptr_t)text_end_addr, PAGE_SIZE),
			  rodata_end = ALIGN_UP((uintptr_t)rodata_end_addr, PAGE_SIZE),
			  data_end = ALIGN_UP((uintptr_t)data_end_addr, PAGE_SIZE);

	uint64_t paddr = executable_address_request.response->physical_base;
	uint64_t vaddr = executable_address_request.response->virtual_base;

	mm_kernel_base = vaddr;

	kprintf("mm: Kernel is loaded physically at %p and virtually at %p\r\n",
			paddr, vaddr);

	for (uintptr_t limine_requests_addr = limine_requests_start;
		 limine_requests_addr < limine_requests_end_addr;
		 limine_requests_addr += PAGE_SIZE) {
		uintptr_t phys = limine_requests_addr - vaddr + paddr;
		virt_map_page(kernel_address_space.directory_base, limine_requests_addr,
					  phys, PT_FLAG_PRESENT | PT_FLAG_NX, false);
	}

	for (uintptr_t text_addr = text_start; text_addr < text_end;
		 text_addr += PAGE_SIZE) {
		uintptr_t phys = text_addr - vaddr + paddr;
		virt_map_page(kernel_address_space.directory_base, text_addr, phys,
					  PT_FLAG_PRESENT, false);
	}

	for (uintptr_t rodata_addr = rodata_start; rodata_addr < rodata_end;
		 rodata_addr += PAGE_SIZE) {
		uintptr_t phys = rodata_addr - vaddr + paddr;
		virt_map_page(kernel_address_space.directory_base, rodata_addr, phys,
					  PT_FLAG_PRESENT | PT_FLAG_NX, false);
	}

	for (uintptr_t data_addr = data_start; data_addr < data_end;
		 data_addr += PAGE_SIZE) {
		uintptr_t phys = data_addr - vaddr + paddr;
		virt_map_page(kernel_address_space.directory_base, data_addr, phys,
					  PT_FLAG_PRESENT | PT_FLAG_WRITE | PT_FLAG_NX, false);
	}

	virt_load_directory(kernel_address_space.directory_base);

	kernel_address_space.mapped_pages = pa_new();
	kernel_address_space.mappings.value_of_node = mmap_value_of_range;

	isr_register_handler(0xE, virt_page_fault_handler);
}

uint64_t mmap_protections_to_pt_flags(int protections) {
	uint64_t ret = PT_FLAG_PRESENT | PT_FLAG_USER;
	if ((protections & PROT_EXEC) == 0) {
		ret |= PT_FLAG_NX;
	}
	if ((protections & PROT_WRITE) != 0) {
		ret |= PT_FLAG_WRITE;
	}
	return ret;
}

void phys_reclaim_memory(void *ptr, size_t size) {
	if ((uintptr_t)ptr > mm_hhdm_offset) {
		ptr = (void *)((uintptr_t)ptr - mm_hhdm_offset);
	}

	uint64_t pfn = ((uintptr_t)ptr + size) >> PAGE_SHIFT;

	if (pfn >= highest_pfn) {
		return;
	}

	size_t page_count = 0;
	spinlock_acquire(&phys_free_pages_list.lock);
	for (uint64_t i = 0; i < ALIGN_DOWN(size, PAGE_SIZE); i += PAGE_SIZE) {
		pfn = (ALIGN_UP((uintptr_t)ptr, PAGE_SIZE) + i) >> PAGE_SHIFT;
		struct page *p = &phys_pfn_database[pfn];
		p->page_frame_number = pfn;
		p->usage = PAGE_USAGE_FREE;
		llist_push_front(&phys_free_pages_list.page_list, &p->page_links);
		phys_free_pages_list.count++;
		page_count++;
	}
	spinlock_release(&phys_free_pages_list.lock);

	kprintf("mm: %zu pages reclaimed\r\n", page_count);
}
