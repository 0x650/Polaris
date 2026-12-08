#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>

static struct mmap_mapped_range *
mmap_find_overlap(struct address_space *addr_space, uintptr_t start,
				  uintptr_t end) {
	rbtree_node_t *node =
		rbtree_search(&addr_space->mappings, start, RB_SEARCH_TYPE_NEAREST_LTE);
	if (node != NULL) {
		struct mmap_mapped_range *range =
			CONTAINER_OF(node, struct mmap_mapped_range, node);
		if (range->base + range->length > start) {
			return range;
		}
	}

	node =
		rbtree_search(&addr_space->mappings, start, RB_SEARCH_TYPE_NEAREST_GT);
	if (node != NULL) {
		struct mmap_mapped_range *range =
			CONTAINER_OF(node, struct mmap_mapped_range, node);
		if (range->base < end) {
			return range;
		}
	}

	return NULL;
}

static void mmap_range_ref_backing(struct mmap_mapped_range *range) {
	if (range->flags & MAP_ANON) {
		if (range->anon_backing != NULL) {
			anon_ref(range->anon_backing);
		}
	} else {
		if (range->resource_backing != NULL) {
			resource_ref(range->resource_backing);
		}
	}
}

static void mmap_range_unref_backing(struct mmap_mapped_range *range) {
	if (range->flags & MAP_ANON) {
		if (range->anon_backing != NULL) {
			anon_unref(range->anon_backing);
		}
	} else {
		if (range->resource_backing != NULL) {
			resource_unref(range->resource_backing);
		}
	}
}

static void mmap_range_advance_offset(struct mmap_mapped_range *range,
									  size_t byte_delta) {
	if (range->flags & MAP_ANON) {
		range->page_offset += byte_delta >> PAGE_SHIFT;
	} else {
		range->resource_offset += (off_t)byte_delta;
	}
}

static struct mmap_mapped_range *
mmap_range_clone_slice(struct mmap_mapped_range *src, uintptr_t slice_start,
					   uintptr_t slice_end, int protections) {
	struct mmap_mapped_range *slice =
		kmalloc(sizeof(struct mmap_mapped_range), 'GNAR');
	if (slice == NULL) {
		return NULL;
	}

	memzero(slice, sizeof(struct mmap_mapped_range));
	slice->base = slice_start;
	slice->length = slice_end - slice_start;
	slice->protections = protections;
	slice->flags = src->flags;
	slice->to_copy = src->to_copy;

	if (src->flags & MAP_ANON) {
		slice->anon_backing = src->anon_backing;
		slice->page_offset =
			src->page_offset + ((slice_start - src->base) >> PAGE_SHIFT);
	} else {
		slice->resource_backing = src->resource_backing;
		slice->resource_offset =
			src->resource_offset + (off_t)(slice_start - src->base);
	}

	mmap_range_ref_backing(slice);
	return slice;
}

static void mmap_unmap_pages(struct address_space *addr_space, uintptr_t start,
							 uintptr_t end) {
	size_t cur_idx = start >> PAGE_SHIFT;
	size_t end_idx = end >> PAGE_SHIFT;

	while (cur_idx < end_idx) {
		mutex_acquire(&addr_space->mapped_pages->lock);
		rbtree_node_t *node =
			rbtree_search(&addr_space->mapped_pages->pages, cur_idx,
						  RB_SEARCH_TYPE_NEAREST_GTE);
		if (node == NULL) {
			mutex_release(&addr_space->mapped_pages->lock);
			break;
		}

		struct page_array_node *pa_node =
			CONTAINER_OF(node, struct page_array_node, node);
		size_t idx = pa_node->index;
		if (idx >= end_idx) {
			mutex_release(&addr_space->mapped_pages->lock);
			break;
		}

		rbtree_remove(&addr_space->mapped_pages->pages, node);
		addr_space->mapped_pages->page_count--;
		mutex_release(&addr_space->mapped_pages->lock);

		phys_free(pa_node->page->page_frame_number << PAGE_SHIFT);

		kfree(pa_node, 'NRGP');
		virt_unmap_page(addr_space->directory_base, idx << PAGE_SHIFT);

		cur_idx = idx + 1;
	}
}

static void mmap_protect_pages(struct address_space *addr_space,
							   struct mmap_mapped_range *range, uintptr_t start,
							   uintptr_t end, int protections) {
	uint64_t base_flags = mmap_protections_to_pt_flags(protections);
	bool is_private = !(range->flags & MAP_SHARED);
	size_t cur_idx = start >> PAGE_SHIFT;
	size_t end_idx = end >> PAGE_SHIFT;

	while (cur_idx < end_idx) {
		mutex_acquire(&addr_space->mapped_pages->lock);
		rbtree_node_t *node =
			rbtree_search(&addr_space->mapped_pages->pages, cur_idx,
						  RB_SEARCH_TYPE_NEAREST_GTE);
		if (node == NULL) {
			mutex_release(&addr_space->mapped_pages->lock);
			break;
		}

		struct page_array_node *pa_node =
			CONTAINER_OF(node, struct page_array_node, node);
		size_t idx = pa_node->index;
		struct page *page = pa_node->page;
		mutex_release(&addr_space->mapped_pages->lock);

		if (idx >= end_idx) {
			break;
		}

		uint64_t pt_flags = base_flags;
		if (is_private && (range->to_copy || page->reference_count > 1)) {
			pt_flags &= ~PT_FLAG_WRITE;
		}

		virt_remap_page(addr_space->directory_base, idx << PAGE_SHIFT,
						pt_flags);

		cur_idx = idx + 1;
	}
}

struct mmap_mapped_range *mmap_find_range(struct address_space *addr_space,
										  uintptr_t addr) {
	rbtree_node_t *node =
		rbtree_search(&addr_space->mappings, addr, RB_SEARCH_TYPE_NEAREST_LTE);
	if (node == NULL) {
		return NULL;
	}

	struct mmap_mapped_range *range =
		CONTAINER_OF(node, struct mmap_mapped_range, node);

	if (addr >= range->base + range->length) {
		return NULL;
	}
	return range;
}

int mmap_map_anon_range(struct address_space *addr_space, uintptr_t base,
						size_t length, int protections, bool reserve) {
	if (length == 0) {
		return -EINVAL;
	}

	mutex_acquire(&addr_space->lock);

	base = ALIGN_DOWN(base, PAGE_SIZE);
	length = ALIGN_UP(length, PAGE_SIZE);

	if (mmap_find_overlap(addr_space, base, base + length) != NULL) {
		mutex_release(&addr_space->lock);
		return -EEXIST;
	}

	struct mmap_mapped_range *range =
		kmalloc(sizeof(struct mmap_mapped_range), 'GNAR');

	if (range == NULL) {
		mutex_release(&addr_space->lock);
		return -ENOMEM;
	}

	memzero(range, sizeof(struct mmap_mapped_range));

	range->base = base;
	range->length = length;
	range->protections = protections;
	range->flags |= MAP_ANON;

	range->anon_backing = anon_new(length);
	if (range->anon_backing == NULL) {
		kfree(range, 'GNAR');
		mutex_release(&addr_space->lock);
		return -ENOMEM;
	}

	if (reserve) {
		for (size_t i = 0; i < length; i += PAGE_SIZE) {
			struct page *page =
				anon_get_page_for_index(range->anon_backing, i >> PAGE_SHIFT);
			if (page == NULL) {
				anon_unref(range->anon_backing);
				kfree(range, 'GNAR');
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}
			if (!pa_add_page_for_index(
					addr_space->mapped_pages,
					ALIGN_DOWN(base + i, PAGE_SIZE) >> PAGE_SHIFT, page)) {
				anon_unref(range->anon_backing);
				kfree(range, 'GNAR');
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}
			virt_map_page(addr_space->directory_base, base + i,
						  page->page_frame_number << PAGE_SHIFT,
						  mmap_protections_to_pt_flags(protections), false);
		}
	}
	rbtree_insert(&addr_space->mappings, &range->node);

	mutex_release(&addr_space->lock);
	return 0;
}

int munmap_range(struct address_space *addr_space, uintptr_t base,
				 size_t length) {
	if (addr_space == NULL || length == 0 || (base & (PAGE_SIZE - 1)) != 0) {
		return -EINVAL;
	}

	uintptr_t cur = base;
	uintptr_t end = base + ALIGN_UP(length, PAGE_SIZE);
	if (end < base) {
		return -EINVAL;
	}

	mutex_acquire(&addr_space->lock);

	struct mmap_mapped_range *range = NULL;
	while ((range = mmap_find_overlap(addr_space, cur, end)) != NULL) {
		uintptr_t range_start = range->base;
		uintptr_t range_end = range->base + range->length;
		uintptr_t cut_start = cur > range_start ? cur : range_start;
		uintptr_t cut_end = end < range_end ? end : range_end;

		if (cut_start == range_start && cut_end == range_end) {
			// Case 1: Unmapping an entire range
			mmap_unmap_pages(addr_space, cut_start, cut_end);
			rbtree_remove(&addr_space->mappings, &range->node);
			mmap_range_unref_backing(range);
			kfree(range, 'GNAR');
		} else if (cut_start == range_start) {
			// Case 2: Slice from the left
			size_t delta = cut_end - range_start;
			mmap_unmap_pages(addr_space, cut_start, cut_end);
			rbtree_remove(&addr_space->mappings, &range->node);
			range->base = cut_end;
			range->length = range_end - cut_end;
			mmap_range_advance_offset(range, delta);
			rbtree_insert(&addr_space->mappings, &range->node);
		} else if (cut_end == range_end) {
			// Case 3: Slice from the right
			mmap_unmap_pages(addr_space, cut_start, cut_end);
			range->length = cut_start - range_start;
		} else {
			// Case 4: Slicing in the middle
			struct mmap_mapped_range *right = mmap_range_clone_slice(
				range, cut_end, range_end, range->protections);
			if (right == NULL) {
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}

			mmap_unmap_pages(addr_space, cut_start, cut_end);
			range->length = cut_start - range_start;
			rbtree_insert(&addr_space->mappings, &right->node);
		}

		cur = cut_end;
		if (cur >= end) {
			break;
		}
	}

	mutex_release(&addr_space->lock);
	return 0;
}

int mprotect_range(struct address_space *addr_space, uintptr_t base,
				   size_t length, int protections) {
	if (addr_space == NULL || length == 0 || (base & (PAGE_SIZE - 1)) != 0) {
		return -EINVAL;
	}

	uintptr_t cur = base;
	uintptr_t end = base + ALIGN_UP(length, PAGE_SIZE);
	if (end < base) {
		return -EINVAL;
	}

	mutex_acquire(&addr_space->lock);

	while (cur < end) {
		struct mmap_mapped_range *range =
			mmap_find_overlap(addr_space, cur, end);
		if (range == NULL || range->base > cur) {
			// Unmapped gap within [base, end)
			mutex_release(&addr_space->lock);
			return -ENOMEM;
		}

		uintptr_t range_start = range->base;
		uintptr_t range_end = range->base + range->length;
		uintptr_t cut_start = cur;
		uintptr_t cut_end = end < range_end ? end : range_end;

		if (range->protections == protections) {
			cur = cut_end;
			continue;
		}

		if (cut_start == range_start && cut_end == range_end) {
			// Case 1: Protecting an entire range
			range->protections = protections;
		} else if (cut_start == range_start) {
			// Case 2: Slice from the left
			struct mmap_mapped_range *left = mmap_range_clone_slice(
				range, range_start, cut_end, protections);
			if (left == NULL) {
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}

			size_t delta = cut_end - range_start;
			rbtree_remove(&addr_space->mappings, &range->node);
			range->base = cut_end;
			range->length = range_end - cut_end;
			mmap_range_advance_offset(range, delta);
			rbtree_insert(&addr_space->mappings, &range->node);
			rbtree_insert(&addr_space->mappings, &left->node);
		} else if (cut_end == range_end) {
			// Case 3: Slice from the right
			struct mmap_mapped_range *right = mmap_range_clone_slice(
				range, cut_start, range_end, protections);
			if (right == NULL) {
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}

			range->length = cut_start - range_start;
			rbtree_insert(&addr_space->mappings, &right->node);
		} else {
			// Case 4: Slicing in the middle
			struct mmap_mapped_range *mid =
				mmap_range_clone_slice(range, cut_start, cut_end, protections);
			struct mmap_mapped_range *right = mmap_range_clone_slice(
				range, cut_end, range_end, range->protections);
			if (mid == NULL || right == NULL) {
				if (mid != NULL) {
					mmap_range_unref_backing(mid);
					kfree(mid, 'GNAR');
				}
				if (right != NULL) {
					mmap_range_unref_backing(right);
					kfree(right, 'GNAR');
				}
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}

			range->length = cut_start - range_start;
			rbtree_insert(&addr_space->mappings, &mid->node);
			rbtree_insert(&addr_space->mappings, &right->node);
		}

		mmap_protect_pages(addr_space, range, cut_start, cut_end, protections);
		cur = cut_end;
	}

	mutex_release(&addr_space->lock);
	return 0;
}

int mmap_clone_ranges(struct address_space *dst, struct address_space *src) {
	mutex_acquire(&src->lock);
	mutex_acquire(&dst->lock);

	RBTREE_FOR_EACH_SAFE(src->mappings, node, next) {
		struct mmap_mapped_range *src_range =
			CONTAINER_OF(node, struct mmap_mapped_range, node);

		struct mmap_mapped_range *dst_range =
			kmalloc(sizeof(struct mmap_mapped_range), 'GNAR');
		if (dst_range == NULL) {
			mutex_release(&dst->lock);
			mutex_release(&src->lock);
			return -ENOMEM;
		}

		memzero(dst_range, sizeof(struct mmap_mapped_range));
		dst_range->base = src_range->base;
		dst_range->length = src_range->length;
		dst_range->protections = src_range->protections;
		dst_range->flags = src_range->flags;

		if (src_range->flags & MAP_ANON) {
			dst_range->anon_backing = src_range->anon_backing;
			dst_range->page_offset = src_range->page_offset;
		} else {
			dst_range->resource_backing = src_range->resource_backing;
			dst_range->resource_offset = src_range->resource_offset;
		}

		mmap_range_ref_backing(dst_range);

		if ((src_range->flags & MAP_SHARED) == 0) {
			src_range->to_copy = true;
			dst_range->to_copy = true;

			mmap_protect_pages(src, src_range, src_range->base,
							   src_range->base + src_range->length,
							   src_range->protections);
		}

		rbtree_insert(&dst->mappings, &dst_range->node);
	}

	mutex_release(&dst->lock);
	mutex_release(&src->lock);
	return 0;
}

void mmap_destroy_ranges(struct address_space *addr_space) {
	RBTREE_FOR_EACH_SAFE(addr_space->mappings, node, next) {
		rbtree_remove(&addr_space->mappings, node);
		struct mmap_mapped_range *range =
			CONTAINER_OF(node, struct mmap_mapped_range, node);
		mmap_range_unref_backing(range);
		kfree(range, 'GNAR');
	}
}
