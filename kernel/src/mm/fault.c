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

int fault_handle(uintptr_t addr, int fault_type) {
	struct thread *running_thread = sched_get_running_thread();
	if (running_thread == NULL || running_thread->mother_proc == NULL ||
		running_thread->mother_proc->addr_space == NULL) {
		return -EINVAL;
	}

	struct address_space *addr_space = running_thread->mother_proc->addr_space;
	uintptr_t faulting_addr = ALIGN_DOWN(addr, PAGE_SIZE);
	size_t faulting_indx = faulting_addr >> PAGE_SHIFT;
	bool is_write = (fault_type & FAULT_TYPE_WRITE) != 0;

	mutex_acquire(&addr_space->lock);

	struct mmap_mapped_range *range = mmap_find_range(addr_space, addr);
	if (range == NULL) {
		mutex_release(&addr_space->lock);
		return -ENOENT;
	}

	if (!fault_check_permissions(range->protections, fault_type)) {
		mutex_release(&addr_space->lock);
		return -EACCES;
	}

	if ((range->flags & MAP_ANON) == 0) {
		mutex_release(&addr_space->lock);
		return -ENOSYS;
	}

	bool is_shared = (range->flags & MAP_SHARED) != 0;

	if (is_write && !is_shared && range->to_copy) {
		if (__atomic_load_n(&range->anon_backing->ref_count, __ATOMIC_ACQUIRE) >
			1) {
			struct anon_backing *new_anon = anon_clone(range->anon_backing);
			if (new_anon == NULL) {
				mutex_release(&addr_space->lock);
				return -ENOMEM;
			}
			anon_unref(range->anon_backing);
			range->anon_backing = new_anon;
		}
		range->to_copy = false;
	}

	size_t anon_idx =
		range->page_offset + ((faulting_addr - range->base) >> PAGE_SHIFT);
	struct page *p =
		is_write && !is_shared
			? anon_cow_page(range->anon_backing, anon_idx)
			: anon_get_page_for_index(range->anon_backing, anon_idx);
	if (p == NULL) {
		mutex_release(&addr_space->lock);
		return -ENOMEM;
	}

	uint64_t pt_flags = mmap_protections_to_pt_flags(range->protections);
	if (!is_shared && (range->to_copy || p->reference_count > 1)) {
		pt_flags &= ~PT_FLAG_WRITE;
	}

	struct page_array_node *mapped_node =
		pa_get_page_node_for_index(addr_space->mapped_pages, faulting_indx);
	if (mapped_node != NULL) {
		mapped_node->page = p;
	} else if (!pa_add_page_for_index(addr_space->mapped_pages, faulting_indx,
									  p)) {
		mutex_release(&addr_space->lock);
		return -ENOMEM;
	}

	phys_ref(p->page_frame_number << PAGE_SHIFT);
	virt_map_page(addr_space->directory_base, faulting_addr,
				  p->page_frame_number << PAGE_SHIFT, pt_flags, false);

	mutex_release(&addr_space->lock);
	return 0;
}
