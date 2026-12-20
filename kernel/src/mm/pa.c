#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/pa.h>
#include <mm/virt.h>

static uintptr_t hyperspace_ptr = VIRT_HYPER_SPACE_ADDRESS;

static uint64_t pa_value_of_node(rbtree_node_t *node) {
	return CONTAINER_OF(node, struct page_array_node, node)->index;
}

struct page_array *pa_new(void) {
	struct page_array *pa = kmalloc(sizeof(struct page_array), 'RAGP');
	if (pa == NULL) {
		return NULL;
	}

	memzero(pa, sizeof(struct page_array));
	pa->pages.value_of_node = pa_value_of_node;

	return pa;
}

struct page *pa_get_page_for_index(struct page_array *pa, size_t index) {
	mutex_acquire(&pa->lock);
	rbtree_node_t *node =
		rbtree_search(&pa->pages, index, RB_SEARCH_TYPE_EXACT);

	struct page *page =
		node != NULL ? CONTAINER_OF(node, struct page_array_node, node)->page
					 : NULL;

	mutex_release(&pa->lock);
	return page;
}

struct page_array_node *pa_get_page_node_for_index(struct page_array *pa,
												   size_t index) {
	mutex_acquire(&pa->lock);
	rbtree_node_t *node =
		rbtree_search(&pa->pages, index, RB_SEARCH_TYPE_EXACT);

	struct page_array_node *page_node =
		node != NULL ? CONTAINER_OF(node, struct page_array_node, node) : NULL;

	mutex_release(&pa->lock);
	return page_node;
}

bool pa_add_page_for_index(struct page_array *pa, size_t index,
						   struct page *page) {
	mutex_acquire(&pa->lock);
	rbtree_node_t *node =
		rbtree_search(&pa->pages, index, RB_SEARCH_TYPE_EXACT);

	if (node != NULL) {
		mutex_release(&pa->lock);
		return false;
	}

	struct page_array_node *pa_node =
		kmalloc(sizeof(struct page_array_node), 'NRGP');
	if (pa_node == NULL) {
		mutex_release(&pa->lock);
		return false;
	}

	memzero(pa_node, sizeof(struct page_array_node));
	pa_node->page = page;
	pa_node->index = index;
	rbtree_insert(&pa->pages, &pa_node->node);
	pa->page_count++;

	mutex_release(&pa->lock);

	return true;
}

void pa_remove_page_at_index(struct page_array *pa, size_t index) {
	mutex_acquire(&pa->lock);
	rbtree_node_t *node =
		rbtree_search(&pa->pages, index, RB_SEARCH_TYPE_EXACT);

	if (node == NULL) {
		mutex_release(&pa->lock);
		return;
	}

	rbtree_remove(&pa->pages, node);
	pa->page_count--;

	struct page_array_node *pa_node =
		CONTAINER_OF(node, struct page_array_node, node);
	phys_free(pa_node->page->page_frame_number << PAGE_SHIFT);
	kfree(pa_node, 'NRGP');

	mutex_release(&pa->lock);
}

void pa_destroy(struct page_array *pa, bool free_pages) {
	if (pa == NULL) {
		return;
	}

	mutex_acquire(&pa->lock);

	RBTREE_FOR_EACH_SAFE(pa->pages, node, next) {
		rbtree_remove(&pa->pages, node);
		struct page_array_node *pa_node =
			CONTAINER_OF(node, struct page_array_node, node);
		if (free_pages) {
			phys_free(pa_node->page->page_frame_number << PAGE_SHIFT);
		}
		kfree(pa_node, 'NRGP');
	}
	pa->page_count = 0;

	mutex_release(&pa->lock);
	kfree(pa, 'RAGP');
}

void *pa_map_in_hyperspace(struct page_array *pa) {
	mutex_acquire(&pa->lock);
	mutex_acquire(&kernel_address_space.lock);

	uintptr_t base = hyperspace_ptr;
	hyperspace_ptr += pa->page_count << PAGE_SHIFT;

	RBTREE_FOR_EACH_SAFE(pa->pages, node, next) {
		struct page_array_node *page_node =
			CONTAINER_OF(node, struct page_array_node, node);
		struct page *page = page_node->page;

		phys_ref(page->page_frame_number << PAGE_SHIFT);
		virt_map_page(kernel_address_space.directory_base,
					  base + (page_node->index << PAGE_SHIFT),
					  page->page_frame_number << PAGE_SHIFT,
					  PT_FLAG_PRESENT | PT_FLAG_WRITE, false);
	}

	mutex_release(&kernel_address_space.lock);
	mutex_release(&pa->lock);
	return (void *)base;
}

void pa_unmap_hyperspace(struct page_array *pa, uintptr_t base) {
	mutex_acquire(&pa->lock);
	mutex_acquire(&kernel_address_space.lock);

	RBTREE_FOR_EACH_SAFE(pa->pages, node, next) {
		struct page_array_node *page_node =
			CONTAINER_OF(node, struct page_array_node, node);
		struct page *page = page_node->page;

		phys_free(page->page_frame_number << PAGE_SHIFT);
		virt_unmap_page(kernel_address_space.directory_base,
						base + (page_node->index << PAGE_SHIFT));
	}
	
	mutex_release(&kernel_address_space.lock);
	mutex_release(&pa->lock);
}
