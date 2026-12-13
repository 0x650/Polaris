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

	struct anon_backing *anon_backing;
	size_t page_offset;

	struct resource *resource_backing;
	off_t resource_offset;

	bool to_copy;

	rbtree_node_t node;
};

uint64_t mmap_protections_to_pt_flags(int protections);

struct mmap_mapped_range *mmap_find_range(struct address_space *addr_space,
										  uintptr_t addr);

int mmap_map_anon_range(struct address_space *addr_space, uintptr_t base,
						size_t length, int protections, int flags,
						bool reserve);
int mmap_map_resource_range(struct address_space *addr_space,
							struct resource *resource, uintptr_t base,
							size_t length, int protections, int flags,
							off_t offset);
int munmap_range(struct address_space *addr_space, uintptr_t base,
				 size_t length);
int mprotect_range(struct address_space *addr_space, uintptr_t base,
				   size_t length, int protections);

int mmap_clone_ranges(struct address_space *dst, struct address_space *src);
void mmap_destroy_ranges(struct address_space *addr_space);

void *syscall_mmap(void *ctx, void *addr, size_t length, int protections,
				   int flags, int fd, off_t offset);
int syscall_munmap(void *ctx, void *addr, size_t length);
int syscall_mprotect(void *ctx, void *addr, size_t length, int protections);

#endif
