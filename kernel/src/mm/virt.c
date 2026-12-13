#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>
#include <mm/pa.h>
#include <mm/virt.h>

struct address_space kernel_address_space = {0};

uint64_t mmap_value_of_range(rbtree_node_t *node) {
	return CONTAINER_OF(node, struct mmap_mapped_range, node)->base;
}

void virt_destroy_address_space(struct address_space *addr_space) {
	if (addr_space == NULL || addr_space == &kernel_address_space) {
		return;
	}

	if (virt_get_directory() == addr_space->directory_base) {
		virt_load_directory(kernel_address_space.directory_base);
	}

	mmap_destroy_ranges(addr_space);
	pa_destroy(addr_space->mapped_pages, false);

	kfree(addr_space, 'CPSA');
}

struct address_space *virt_new_address_space(void) {
	struct address_space *addr_space =
		kmalloc(sizeof(struct address_space), 'CPSA');
	if (addr_space == NULL) {
		return NULL;
	}

	memzero(addr_space, sizeof(struct address_space));

	addr_space->directory_base = virt_new_directory_base();
	if (addr_space->directory_base == 0) {
		kfree(addr_space, 'CPSA');
		return NULL;
	}

	addr_space->mapped_pages = pa_new();
	if (addr_space->mapped_pages == NULL) {
		kfree(addr_space, 'CPSA');
		return NULL;
	}

	virt_setup_directory(addr_space->directory_base);

	addr_space->mmap_next_free_base = VIRT_USER_INITIAL_MMAP_FREE_BASE;
	addr_space->mappings.value_of_node = mmap_value_of_range;

	return addr_space;
}

struct address_space *virt_clone_address_space(struct address_space *src) {
	struct address_space *dst = virt_new_address_space();
	if (dst == NULL) {
		return NULL;
	}

	int ret = mmap_clone_ranges(dst, src);
	if (ret < 0) {
		virt_destroy_address_space(dst);
		return NULL;
	}

	return dst;
}

bool virt_validate_pointer(struct address_space *addr_space, void *ptr,
						   size_t length) {
	mutex_acquire(&addr_space->lock);

	struct mmap_mapped_range *range =
		mmap_find_range(addr_space, (uintptr_t)ptr);

	bool res = false;
	if (range != NULL) {
		res = (uintptr_t)ptr >= range->base &&
			  (uintptr_t)ptr + length <= range->base + range->length;
	}

	mutex_release(&addr_space->lock);

	return res;
}
