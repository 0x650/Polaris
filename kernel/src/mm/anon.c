#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/anon.h>
#include <mm/phys.h>
#include <mm/virt.h>
#include <stdatomic.h>

struct anon_backing *anon_new(size_t length) {
	struct anon_backing *an = kmalloc(sizeof(struct anon_backing), 'NONA');
	if (an == NULL) {
		return NULL;
	}

	memzero(an, sizeof(struct anon_backing));

	an->length = length;
	an->ref_count = 1;

	an->pages = pa_new();
	if (an->pages == NULL) {
		kfree(an, 'NONA');
		return NULL;
	}

	return an;
}

static void anon_destroy(struct anon_backing *anon) {
	pa_destroy(anon->pages, true);
	kfree(anon, 'NONA');
}

struct page *anon_get_page_for_index(struct anon_backing *anon, size_t index) {
	if (index >= anon->length) {
		return NULL;
	}

	mutex_acquire(&anon->lock);

	struct page *page = pa_get_page_for_index(anon->pages, index);
	if (page != NULL) {
		mutex_release(&anon->lock);
		return page;
	}

	bool zeroed = false;
	uint64_t p = phys_alloc_zeroed(PAGE_USAGE_ANON, &zeroed);
	if (p == 0) {
		mutex_release(&anon->lock);
		return NULL;
	}

	if (!zeroed) {
		memzero(virt_phys_to_virt(p), PAGE_SIZE);
	}

	page = phys_addr_to_page(p);
	if (!pa_add_page_for_index(anon->pages, index, page)) {
		phys_free(page->page_frame_number << PAGE_SHIFT);
		mutex_release(&anon->lock);
		return false;
	}

	mutex_release(&anon->lock);

	return page;
}

struct anon_backing *anon_clone(struct anon_backing *src) {
	struct anon_backing *dst = anon_new(src->length);
	if (dst == NULL) {
		return NULL;
	}

	mutex_acquire(&src->lock);
	RBTREE_FOR_EACH_SAFE(src->pages->pages, node, next) {
		struct page_array_node *pa_node =
			CONTAINER_OF(node, struct page_array_node, node);
		uint64_t phys = pa_node->page->page_frame_number << PAGE_SHIFT;
		phys_ref(phys);
		if (!pa_add_page_for_index(dst->pages, pa_node->index, pa_node->page)) {
			phys_free(phys);
			mutex_release(&src->lock);
			anon_unref(dst);
			return NULL;
		}
	}
	mutex_release(&src->lock);

	return dst;
}

struct page *anon_cow_page(struct anon_backing *anon, size_t index) {
	if (index >= anon->length) {
		return NULL;
	}

	mutex_acquire(&anon->lock);

	struct page_array_node *page_node =
		pa_get_page_node_for_index(anon->pages, index);

	if (page_node == NULL) {
		bool zeroed = false;
		uint64_t phys = phys_alloc_zeroed(PAGE_USAGE_ANON, &zeroed);
		if (phys == 0) {
			mutex_release(&anon->lock);
			return NULL;
		}
		if (!zeroed) {
			memzero(virt_phys_to_virt(phys), PAGE_SIZE);
		}

		struct page *page = phys_addr_to_page(phys);
		if (!pa_add_page_for_index(anon->pages, index, page)) {
			phys_free(phys);
			mutex_release(&anon->lock);
			return NULL;
		}

		mutex_release(&anon->lock);
		return page;
	}

	if (page_node->page->reference_count == 1) {
		struct page *page = page_node->page;
		mutex_release(&anon->lock);
		return page;
	}

	uint64_t new_phys = phys_alloc(PAGE_USAGE_ANON);
	if (new_phys == 0) {
		mutex_release(&anon->lock);
		return NULL;
	}

	uint64_t old_phys = page_node->page->page_frame_number << PAGE_SHIFT;
	memcpy(virt_phys_to_virt(new_phys), virt_phys_to_virt(old_phys), PAGE_SIZE);

	struct page *new_page = phys_addr_to_page(new_phys);
	page_node->page = new_page;
	phys_free(old_phys);

	mutex_release(&anon->lock);
	return new_page;
}

struct page *anon_lookup_page(struct anon_backing *anon, size_t index) {
	if (anon == NULL || index >= anon->length) {
		return NULL;
	}

	mutex_acquire(&anon->lock);
	struct page *page = pa_get_page_for_index(anon->pages, index);
	mutex_release(&anon->lock);
	return page;
}

struct page *anon_cow_from_page(struct anon_backing *anon, size_t index,
								struct page *page, size_t length) {
	if (anon == NULL || page == NULL || index >= anon->length) {
		return NULL;
	}

	mutex_acquire(&anon->lock);

	struct page_array_node *existing =
		pa_get_page_node_for_index(anon->pages, index);
	if (existing != NULL) {
		mutex_release(&anon->lock);
		return anon_cow_page(anon, index);
	}

	bool zeroed = false;
	uint64_t new_phys = phys_alloc_zeroed(PAGE_USAGE_ANON, &zeroed);
	if (new_phys == 0) {
		mutex_release(&anon->lock);
		return NULL;
	}

	uint8_t *dst = virt_phys_to_virt(new_phys);
	uint8_t *src = virt_phys_to_virt(page->page_frame_number << PAGE_SHIFT);

	if (!zeroed) {
		memzero(dst, PAGE_SIZE);
	}

	memcpy(dst, src, length);

	struct page *new_page = phys_addr_to_page(new_phys);
	if (!pa_add_page_for_index(anon->pages, index, new_page)) {
		phys_free(new_phys);
		mutex_release(&anon->lock);
		return NULL;
	}

	mutex_release(&anon->lock);
	return new_page;
}

void anon_ref(struct anon_backing *anon) {
	__atomic_add_fetch(&anon->ref_count, 1, __ATOMIC_SEQ_CST);
}

void anon_unref(struct anon_backing *anon) {
	if (__atomic_sub_fetch(&anon->ref_count, 1, __ATOMIC_SEQ_CST) == 0) {
		anon_destroy(anon);
	}
}
