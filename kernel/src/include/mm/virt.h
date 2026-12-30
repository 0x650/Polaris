#ifndef VIRT_H
#define VIRT_H

#include <klibc/rbtree.h>
#include <locks/mutex.h>
#include <mm/mminit.h>
#include <mm/pa.h>

struct address_space {
	struct mutex lock;
	uintptr_t mmap_next_free_base;
	uint64_t directory_base;
	struct page_array *mapped_pages;
	rbtree_t mappings;
};

extern struct address_space kernel_address_space;

void *virt_phys_to_virt(uint64_t phys);
void *virt_map_mmio(uint64_t phys, size_t size);

uint64_t virt_new_directory_base(void);
void virt_setup_directory(uint64_t directory_base);
void virt_load_directory(uint64_t directory_base);
uint64_t virt_get_directory(void);

bool virt_map_page(uint64_t directory_base, uint64_t virt_addr,
				   uint64_t phys_addr, uint64_t flags, bool large);
bool virt_remap_page(uint64_t directory_base, uintptr_t virt, uint64_t flags);
bool virt_unmap_page(uint64_t directory_base, uintptr_t virt);

struct address_space *virt_new_address_space(void);
void virt_destroy_address_space(struct address_space *addr_space);
struct address_space *virt_clone_address_space(struct address_space *src);

bool virt_validate_pointer(struct address_space *addr_space, void *ptr,
						   size_t length);
static inline bool virt_is_pointer_in_user_range(void *ptr) {
	return ((uintptr_t)ptr <= VIRT_USER_MAX_ADDRESS);
}

struct auxval;

int virt_setup_stack_for_exec(struct address_space *addr_space,
							  uintptr_t stack_base, size_t stack_size,
							  char **argv, char **envp, struct auxval *auxv,
							  uintptr_t *sp);

#endif
