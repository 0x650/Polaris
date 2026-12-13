#ifndef PA_H
#define PA_H

#include <klibc/rbtree.h>
#include <locks/mutex.h>
#include <mm/phys.h>

struct page_array_node {
	size_t index;
	struct page *page;
	union {
		uint64_t x;
		struct {
			uint64_t dirty : 1;
			uint64_t write_back : 1;
		};
	};
	llist_node_t d_links;
	rbtree_node_t node;
};

struct page_array {
	struct mutex lock;
	size_t page_count;
	rbtree_t pages;
};

struct page_array *pa_new(void);

struct page *pa_get_page_for_index(struct page_array *pa, size_t index);
struct page_array_node *pa_get_page_node_for_index(struct page_array *pa,
												   size_t index);
bool pa_add_page_for_index(struct page_array *pa, size_t index,
						   struct page *page);
void pa_remove_page_at_index(struct page_array *pa, size_t index);

void pa_destroy(struct page_array *pa, bool free_pages);

void *pa_map_in_hyperspace(struct page_array *pa);
void pa_unmap_hyperspace(struct page_array *pa, uintptr_t base);

#endif
