#ifndef PHYS_H
#define PHYS_H

#include <klibc/llist.h>
#include <locks/spinlock.h>
#include <mm/mminit.h>
#include <stddef.h>
#include <stdint.h>

enum page_usage {
	PAGE_USAGE_RESERVED = 0,
	PAGE_USAGE_FREE,
	PAGE_USAGE_ZEROED,
	PAGE_USAGE_PT,
	PAGE_USAGE_DMA,
	PAGE_USAGE_KERNEL_HEAP,
	PAGE_USAGE_KERNEL_MODULE,
	PAGE_USAGE_ANON,
	PAGE_USAGE_SHARED,
	PAGE_USAGE_FAKE
};

struct page {
	union {
		uint64_t x;
		struct {
			uint64_t page_frame_number : 37;
			uint64_t usage : 8;
			uint64_t reference_count : 16;
		};
	};
	llist_node_t page_links;
};

struct page_list {
	size_t count;
	struct spinlock lock;
	llist_t page_list;
};

uint64_t phys_alloc(enum page_usage usage);
uint64_t phys_alloc_zeroed(enum page_usage usage, bool *zeroed);
void phys_free(uint64_t phys);
void phys_ref(uint64_t phys);
struct page *phys_addr_to_page(uint64_t phys);

void phys_reclaim_memory(void *ptr, size_t size);

#endif
