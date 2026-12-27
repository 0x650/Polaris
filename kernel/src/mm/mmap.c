#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>
#include <sched/process.h>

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
	if (range->anon_backing != NULL) {
		anon_ref(range->anon_backing);
	}
	if (range->resource_backing != NULL) {
		resource_ref(range->resource_backing);
	}
}

static void mmap_range_unref_backing(struct mmap_mapped_range *range) {
	if (range->anon_backing != NULL) {
		anon_unref(range->anon_backing);
	}
	if (range->resource_backing != NULL) {
		resource_unref(range->resource_backing);
	}
}

static void mmap_range_advance_offset(struct mmap_mapped_range *range,
									  size_t byte_delta) {
	if (range->anon_backing != NULL) {
		range->page_offset += byte_delta >> PAGE_SHIFT;
	}
	if (range->resource_backing != NULL) {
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

	size_t delta = slice_start - src->base;
	if (src->anon_backing != NULL) {
		slice->anon_backing = src->anon_backing;
		slice->page_offset = src->page_offset + (delta >> PAGE_SHIFT);
	}
	if (src->resource_backing != NULL) {
		slice->resource_backing = src->resource_backing;
		slice->resource_offset = src->resource_offset + (off_t)delta;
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

		if (pa_node->page->usage != PAGE_USAGE_FAKE) {
			phys_free(pa_node->page->page_frame_number << PAGE_SHIFT);
		}

		rbtree_remove(&addr_space->mapped_pages->pages, node);
		addr_space->mapped_pages->page_count--;
		mutex_release(&addr_space->mapped_pages->lock);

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
		if (is_private) {
			bool still_backing_page = false;
			if ((range->flags & MAP_ANON) == 0) {
				if (range->anon_backing == NULL) {
					still_backing_page = true;
				} else {
					size_t anon_idx =
						range->page_offset +
						(((idx << PAGE_SHIFT) - range->base) >> PAGE_SHIFT);
					if (anon_lookup_page(range->anon_backing, anon_idx) !=
						page) {
						still_backing_page = true;
					}
				}
			}

			if (still_backing_page || range->to_copy ||
				page->reference_count > 1) {
				pt_flags &= ~PT_FLAG_WRITE;
			}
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
						size_t length, int protections, int flags,
						bool reserve) {
	if (length == 0) {
		return -EINVAL;
	}

	base = ALIGN_DOWN(base, PAGE_SIZE);
	length = ALIGN_UP(length, PAGE_SIZE);

	mutex_acquire(&addr_space->lock);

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
	range->flags = flags | MAP_ANON;

	range->anon_backing = anon_new(length >> PAGE_SHIFT);
	if (range->anon_backing == NULL) {
		kfree(range, 'GNAR');
		mutex_release(&addr_space->lock);
		return -ENOMEM;
	}

	if (reserve) {
		for (size_t i = 0; i < length; i += PAGE_SIZE) {
			struct page *page =
				anon_get_page_for_index(range->anon_backing, i >> PAGE_SHIFT);
			if (page == NULL ||
				!pa_add_page_for_index(addr_space->mapped_pages,
									   (base + i) >> PAGE_SHIFT, page)) {
				mmap_unmap_pages(addr_space, base, base + i);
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

int mmap_map_resource_range(struct address_space *addr_space,
							struct resource *resource, uintptr_t base,
							size_t length, int protections, int flags,
							off_t offset) {
	if (resource == NULL || length == 0 || offset < 0 ||
		(offset & (PAGE_SIZE - 1)) != 0) {
		return -EINVAL;
	}

	base = ALIGN_DOWN(base, PAGE_SIZE);
	length = ALIGN_UP(length, PAGE_SIZE);

	if (resource->ops.get_page == NULL) {
		return -ENODEV;
	}

	mutex_acquire(&addr_space->lock);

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
	range->flags = flags & ~MAP_ANON;
	range->resource_backing = resource;
	range->resource_offset = offset;

	resource_ref(resource);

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

	dst->mmap_next_free_base = src->mmap_next_free_base;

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

		dst_range->anon_backing = src_range->anon_backing;
		dst_range->page_offset = src_range->page_offset;

		dst_range->resource_backing = src_range->resource_backing;
		dst_range->resource_offset = src_range->resource_offset;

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

void *syscall_mmap(void *ctx, void *addr, size_t length, int protections,
				   int flags, int fd, off_t offset) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;
	struct address_space *addr_space = running_proc->addr_space;

	if (addr != NULL && !virt_is_pointer_in_user_range(addr)) {
		return (void *)-EINVAL;
	}

	if (length == 0) {
		return (void *)-EINVAL;
	}

	length = ALIGN_UP(length, PAGE_SIZE);
	addr = (void *)ALIGN_DOWN((uintptr_t)addr, PAGE_SIZE);

	if (!virt_is_pointer_in_user_range(addr + length)) {
		return (void *)-EINVAL;
	}

	int ret = 0;

	if ((flags & MAP_PRIVATE) != 0 && (flags & MAP_SHARED) != 0) {
		return (void *)-EINVAL;
	}

	// Incase the mapping fails we incremented the next free base either way.
	// There should be a better way to handle finding free ranges.
	if ((flags & MAP_FIXED) == 0) {
		mutex_acquire(&addr_space->lock);
		addr = (void *)addr_space->mmap_next_free_base;
		addr_space->mmap_next_free_base += length + PAGE_SIZE;
		mutex_release(&addr_space->lock);
	} else {
		// Disallow mapping NULL because its evil
		if (addr == NULL) {
			return (void *)-EINVAL;
		}
		ret = munmap_range(addr_space, (uintptr_t)addr, length);
		if (ret < 0) {
			return (void *)(intptr_t)ret;
		}
	}

	if ((flags & MAP_ANON) != 0) {
		ret = mmap_map_anon_range(addr_space, (uintptr_t)addr, length,
								  protections, flags, false);
	} else {
		struct resource_handle *handle =
			vfs_get_handle_for_fd(running_proc, fd);

		if (handle == NULL) {
			return (void *)-EBADF;
		}

		int accmode = handle->flags & O_ACCMODE;

		if (accmode == O_WRONLY) {
			return (void *)-EACCES;
		}

		if ((flags & MAP_SHARED) != 0 && (protections & PROT_WRITE) != 0 &&
			accmode != O_RDWR) {
			return (void *)-EACCES;
		}

		ret = mmap_map_resource_range(addr_space, handle->res, (uintptr_t)addr,
									  length, protections, flags, offset);
	}

	return ret < 0 ? (void *)(intptr_t)ret : addr;
}

int syscall_munmap(void *ctx, void *addr, size_t length) {
	(void)ctx;

	if (!virt_is_pointer_in_user_range(addr)) {
		return -EINVAL;
	}

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;
	struct address_space *addr_space = running_proc->addr_space;

	return munmap_range(addr_space, (uintptr_t)addr, length);
}

int syscall_mprotect(void *ctx, void *addr, size_t length, int protections) {
	(void)ctx;

	if (!virt_is_pointer_in_user_range(addr)) {
		return -EINVAL;
	}

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;
	struct address_space *addr_space = running_proc->addr_space;

	return mprotect_range(addr_space, (uintptr_t)addr, length, protections);
}
