#ifndef MMAP_H
#define MMAP_H

#include <mm/anon.h>
#include <mm/virt.h>
#include <sys/mman.h>
#include <vfs/resource.h>

struct mmap_mapped_range {
	uintptr_t base;
	size_t length;

	int protections;
	int flags;

	union {
		struct {
			struct anon_backing *anon_backing;
			size_t page_offset;
		};
		struct {
			struct resource *resource_backing;
			off_t resource_offset;
		};
	};

	bool to_copy;

	rbtree_node_t node;
};

uint64_t mmap_protections_to_pt_flags(int protections);

struct mmap_mapped_range *mmap_find_range(struct address_space *addr_space,
										  uintptr_t addr);

int mmap_map_anon_range(struct address_space *addr_space, uintptr_t base,
						size_t length, int protections, bool reserve);
int munmap_range(struct address_space *addr_space, uintptr_t base,
				 size_t length);
int mprotect_range(struct address_space *addr_space, uintptr_t base,
				   size_t length, int protections);

int mmap_clone_ranges(struct address_space *dst, struct address_space *src);
void mmap_destroy_ranges(struct address_space *addr_space);

#endif
