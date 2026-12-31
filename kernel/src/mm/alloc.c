#include "tlsf/tlsf.h"
#include <debug/debug.h>
#include <klibc/mem.h>
#include <klibc/misc.h>
#include <locks/spinlock.h>
#include <mm/alloc.h>
#include <mm/phys.h>
#include <mm/virt.h>
#include <stdint.h>

struct alloc_header {
	uint32_t tag;
	size_t length;
};

static uintptr_t kernel_heap_ptr = VIRT_HEAP_ALLOCATION_ADDRESS;
static struct spinlock kernel_heap_lock = {0};
static tlsf_t tlsf_g = {0};

#define HEAP_CANARY 0x170AEFE111EA701A

void *tlsf_resize(tlsf_t *t, size_t req_size) {
	(void)t;

	size_t current_size = kernel_heap_ptr - VIRT_HEAP_ALLOCATION_ADDRESS;
	if (current_size >= req_size) {
		return (void *)VIRT_HEAP_ALLOCATION_ADDRESS;
	}

	current_size = ALIGN_UP(req_size, PAGE_SIZE);

	for (size_t i = 0; i < current_size; i += PAGE_SIZE) {
		uint64_t p = phys_alloc(PAGE_USAGE_KERNEL_HEAP);
		if (p == 0) {
			PANIC("Failed to resize the kernel heap!");
		}
		virt_map_page(kernel_address_space.directory_base, kernel_heap_ptr + i,
					  p, PT_FLAG_PRESENT | PT_FLAG_WRITE | PT_FLAG_NX, false);
	}

	kernel_heap_ptr += current_size;

	return (void *)VIRT_HEAP_ALLOCATION_ADDRESS;
}

void *kmalloc(size_t size, uint32_t tag) {
	if (size == 0) {
		return NULL;
	}

	size_t length = size;
	size += sizeof(struct alloc_header);

#ifdef HEAP_TRACKING
	size += sizeof(uint64_t);
#endif

	size = ALIGN_UP(size, 0x10);

	spinlock_acquire(&kernel_heap_lock);

	struct alloc_header *allocation = tlsf_aalloc(&tlsf_g, 0x10, size);
	if (allocation == NULL) {
		spinlock_release(&kernel_heap_lock);
		return NULL;
	}

	allocation->tag = tag;
	allocation->length = length;

#ifdef HEAP_TRACKING
	uint64_t canary = HEAP_CANARY;
	memcpy((uint8_t *)(allocation + 1) + length, &canary, sizeof(canary));
	if (tracked_count < MAX_TRACKED_ALLOCS) {
		tracked_allocs[tracked_count++] = allocation;
	}
	memset(allocation + 1, 0x5A, length);
#endif

	spinlock_release(&kernel_heap_lock);

	return allocation + 1;
}

void kfree(void *ptr, uint32_t tag) {
	if (((uintptr_t)ptr) % 0x10) {
		PANIC("Tried to free %p which is not aligned to 16 bytes!", ptr);
	}

	struct alloc_header *allocation = ((struct alloc_header *)ptr - 1);
	if (allocation->tag != tag) {
		PANIC("Tried to free %p using the wrong tag! Expected %x got %x", ptr,
			  allocation->tag, tag);
	}

	// Just incase we double free somewhere this will catch it
	allocation->tag = 'PAEH';

	spinlock_acquire(&kernel_heap_lock);

#ifdef HEAP_TRACKING
	uint64_t canary = 0;
	memcpy(&canary, ptr + allocation->length, sizeof(canary));
	if (canary != HEAP_CANARY) {
		PANIC("Heap canary smashed ptr %p tag %x got %lx", ptr, tag, canary);
	}
	memset(allocation + 1, 0xC4, allocation->length);
#endif

	tlsf_free(&tlsf_g, allocation);

	spinlock_release(&kernel_heap_lock);
}

[[gnu::used, gnu::retain]]
void *krealloc(void *ptr, size_t new_size) {
	if (ptr == NULL) {
		PANIC("krealloc called on NULL?");
	}

	if (((uintptr_t)ptr) % 0x10) {
		PANIC("Tried to realloc %p which is not aligned to 16 bytes!", ptr);
	}

	struct alloc_header *allocation = ((struct alloc_header *)ptr - 1);

	void *new = kmalloc(new_size, allocation->tag);

	if (new == NULL) {
		return NULL;
	}

	memcpy(new, ptr, MIN(new_size, allocation->length));

	kfree(ptr, allocation->tag);

	return new;
}

void *kaalloc(size_t size, size_t alignment, uint32_t tag) {
	size_t length = size;
	size += ALIGN_UP(sizeof(struct alloc_header), alignment);
	size = ALIGN_UP(size, alignment);

	if (alignment % 0x10 != 0) {
		return NULL;
	}

	spinlock_acquire(&kernel_heap_lock);

	struct alloc_header *allocation = tlsf_aalloc(&tlsf_g, alignment, size);
	if (allocation == NULL) {
		spinlock_release(&kernel_heap_lock);
		return NULL;
	}

	allocation->tag = tag;
	allocation->length = length;

	spinlock_release(&kernel_heap_lock);

	return (void *)((uintptr_t)allocation +
					ALIGN_UP(sizeof(struct alloc_header), alignment));
}

void kafree(void *ptr, size_t alignment, uint32_t tag) {
	if (((uintptr_t)ptr) % alignment) {
		PANIC("Tried to free %p which is not aligned to %zu bytes!", ptr,
			  alignment);
	}

	struct alloc_header *allocation =
		(struct alloc_header *)((uintptr_t)ptr -
								ALIGN_UP(sizeof(struct alloc_header),
										 alignment));
	if (allocation->tag != tag) {
		PANIC("Tried to free %p using the wrong tag! Expected %x got %x", ptr,
			  allocation->tag, tag);
	}

	// Just incase we double free somewhere this will catch it
	allocation->tag = 'PAEH';

	spinlock_acquire(&kernel_heap_lock);

	tlsf_free(&tlsf_g, allocation);

	spinlock_release(&kernel_heap_lock);
}