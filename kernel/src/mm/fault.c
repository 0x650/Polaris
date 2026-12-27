#include <errno.h>
#include <klibc/mem.h>
#include <mm/fault.h>
#include <mm/mmap.h>
#include <sched/process.h>
#include <sched/sched.h>
#include <sched/thread.h>

static bool fault_check_permissions(int protections, int fault_type) {
	if ((fault_type & FAULT_TYPE_WRITE) != 0 &&
		(protections & PROT_WRITE) == 0) {
		return false;
	}
	if ((fault_type & FAULT_TYPE_READ) != 0 && (protections & PROT_READ) == 0) {
		return false;
	}
	if ((protections & (PROT_READ | PROT_WRITE | PROT_EXEC)) == 0) {
		return false;
	}
	return true;
}

static int
fault_setup_anon_backing_for_write_fault(struct mmap_mapped_range *range) {
	if (range->anon_backing == NULL) {
		range->anon_backing = anon_new(range->length >> PAGE_SHIFT);
		if (range->anon_backing == NULL) {
			return -ENOMEM;
		}
		range->page_offset = 0;
		range->to_copy = false;
		return 0;
	}

	if (range->to_copy) {
		if (range->anon_backing->ref_count > 1) {
			struct anon_backing *new_anon = anon_clone(range->anon_backing);
			if (new_anon == NULL) {
				return -ENOMEM;
			}
			anon_unref(range->anon_backing);
			range->anon_backing = new_anon;
		}
		range->to_copy = false;
	}

	return 0;
}

int fault_handle(uintptr_t addr, int fault_type) {
	struct thread *running_thread = sched_get_running_thread();
	if (running_thread == NULL || running_thread->mother_proc == NULL ||
		running_thread->mother_proc->addr_space == NULL) {
		return -EINVAL;
	}

	struct address_space *addr_space = running_thread->mother_proc->addr_space;
	uintptr_t faulting_addr = ALIGN_DOWN(addr, PAGE_SIZE);
	size_t faulting_idx = faulting_addr >> PAGE_SHIFT;
	bool is_write_fault = (fault_type & FAULT_TYPE_WRITE) != 0;

	mutex_acquire(&addr_space->lock);

	struct mmap_mapped_range *range = mmap_find_range(addr_space, addr);
	if (range == NULL) {
		mutex_release(&addr_space->lock);
		return -EFAULT;
	}

	if (!fault_check_permissions(range->protections, fault_type)) {
		mutex_release(&addr_space->lock);
		return -EACCES;
	}

	bool is_shared_range = (range->flags & MAP_SHARED) != 0;
	size_t range_page_offset = (faulting_addr - range->base) >> PAGE_SHIFT;

	struct page *p = NULL;
	uint64_t pt_flags = mmap_protections_to_pt_flags(range->protections);

	if ((range->flags & MAP_ANON) != 0) {
		if (is_write_fault && !is_shared_range) {
			int ret = fault_setup_anon_backing_for_write_fault(range);
			if (ret < 0) {
				mutex_release(&addr_space->lock);
				return ret;
			}
		}

		size_t anon_idx = range->page_offset + range_page_offset;
		p = (is_write_fault && !is_shared_range)
				? anon_cow_page(range->anon_backing, anon_idx)
				: anon_get_page_for_index(range->anon_backing, anon_idx);
		if (p == NULL) {
			mutex_release(&addr_space->lock);
			return -ENOMEM;
		}

		if (!is_shared_range && (range->to_copy || p->reference_count > 1)) {
			pt_flags &= ~PT_FLAG_WRITE;
		}
	} else {
		struct resource *res = range->resource_backing;
		if (res == NULL || res->ops.get_page == NULL) {
			mutex_release(&addr_space->lock);
			return -ENODEV;
		}

		off_t file_off =
			range->resource_offset + (range_page_offset << PAGE_SHIFT);
		if (file_off < 0) {
			mutex_release(&addr_space->lock);
			return -EFAULT;
		}

		size_t length = PAGE_SIZE;
		if (S_ISREG(res->stat.st_mode)) {
			if (file_off >= ALIGN_UP(res->stat.st_size, PAGE_SIZE)) {
				mutex_release(&addr_space->lock);
				return -EFAULT;
			}
			if (file_off + PAGE_SIZE > res->stat.st_size) {
				length = res->stat.st_size - file_off;
			}
		}

		size_t file_page_idx = file_off >> PAGE_SHIFT;

		if (is_shared_range) {
			p = res->ops.get_page(res, range->flags, file_page_idx);
			if (p == NULL) {
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}
		} else if (!is_write_fault) {
			struct page *anon_page =
				range->anon_backing != NULL
					? anon_lookup_page(range->anon_backing,
									   range->page_offset + range_page_offset)
					: NULL;

			if (anon_page != NULL) {
				p = anon_page;
				if (range->to_copy || p->reference_count > 1) {
					pt_flags &= ~PT_FLAG_WRITE;
				}
			} else {
				p = res->ops.get_page(res, range->flags, file_page_idx);
				if (p == NULL) {
					mutex_release(&addr_space->lock);
					return -ENOMEM;
				}
				pt_flags &= ~PT_FLAG_WRITE;
			}
		} else {
			int ret = fault_setup_anon_backing_for_write_fault(range);
			if (ret < 0) {
				mutex_release(&addr_space->lock);
				return ret;
			}

			size_t anon_idx = range->page_offset + range_page_offset;
			if (anon_lookup_page(range->anon_backing, anon_idx) != NULL) {
				p = anon_cow_page(range->anon_backing, anon_idx);
			} else {
				struct page *src_page =
					res->ops.get_page(res, range->flags, file_page_idx);
				if (src_page == NULL) {
					mutex_release(&addr_space->lock);
					return -ENOMEM;
				}
				p = anon_cow_from_page(range->anon_backing, anon_idx, src_page,
									   length);
			}

			if (p == NULL) {
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}
		}
	}

	struct page_array_node *mapped_node =
		pa_get_page_node_for_index(addr_space->mapped_pages, faulting_idx);
	if (mapped_node != NULL) {
		mapped_node->page = p;
	} else if (!pa_add_page_for_index(addr_space->mapped_pages, faulting_idx,
									  p)) {
		mutex_release(&addr_space->lock);
		return -ENOMEM;
	}

	if (p->usage != PAGE_USAGE_FAKE) {
		phys_ref(p->page_frame_number << PAGE_SHIFT);
	}

	virt_map_page(addr_space->directory_base, faulting_addr,
				  p->page_frame_number << PAGE_SHIFT, pt_flags, false);

	mutex_release(&addr_space->lock);
	return 0;
}
