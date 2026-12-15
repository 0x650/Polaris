#include <errno.h>
#include <klibc/elf.h>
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

int virt_setup_stack_for_exec(struct address_space *addr_space,
							  uintptr_t stack_base, size_t stack_size,
							  char **argv, char **envp, struct auxval *auxv,
							  uintptr_t *sp) {

	if (sp == NULL) {
		return -EFAULT;
	}

	mutex_acquire(&addr_space->lock);
	struct mmap_mapped_range *range = mmap_find_range(addr_space, stack_base);
	mutex_release(&addr_space->lock);

	if (range == NULL) {
		return -EFAULT;
	}

	if (range->anon_backing == NULL) {
		return -EFAULT;
	}

	void *hyperspace = pa_map_in_hyperspace(range->anon_backing->pages);
	if (hyperspace == NULL) {
		return -ENOMEM;
	}

	// Reusing the same code from Polaris 1
	// Our goal is to the setup the stack in this manner
	/*
	 * 	0x70000000000 - "USER=root\0" 	// envp[0][9]
	 * 	0x6fffffffff6 - proc->name 		// argv[0][255]
	 *	0x6fffffffef6 - 0x0, 0x0		// zeros
	 *	0x6fffffffee6 - AT_ENTRY
	 *	0x6fffffffede - 0x400789		// example values
	 *	0x6fffffffed6 - AT_PHDR
	 *	0x6fffffffece - 2
	 *	0x6fffffffec6 - AT_PHENT
	 *	0x6fffffffebe - 7
	 *	0x6fffffffeb6 - AT_PHNUM
	 *	0x6fffffffeae - 5
	 *	0x6fffffffea6 - 0x0 			// START OF ENVP
	 *	0x6fffffffe9e - 0x6fffffffff6	// pointer to envp[0]
	 *  0x6fffffffe96 - 0x0				// START OF ARGV
	 *	0x6fffffffe8e - 0x6fffffffef6	// pointer to argv[0]
	 *  0x6fffffffe86 - 1				// argc
	 */

	uintptr_t *stack = (uint64_t *)(hyperspace + stack_size);
	int envp_len = 0;
	uintptr_t address_difference = 0;

	uint8_t *stack_but_in_bytes = (uint8_t *)stack;

	for (envp_len = 0; envp[envp_len] != NULL; envp_len++) {
		stack_but_in_bytes -= (strlen(envp[envp_len]) + 1);
		memcpy((void *)stack_but_in_bytes, envp[envp_len],
			   strlen(envp[envp_len]) + 1);
	}

	stack = (uintptr_t *)stack_but_in_bytes;
	address_difference =
		(uintptr_t)(hyperspace + stack_size) - (uintptr_t)stack;

	uintptr_t addr_to_env = (stack_base + stack_size) - address_difference;

	int argv_len = 0;
	for (argv_len = 0; argv[argv_len] != NULL; argv_len++) {
		stack_but_in_bytes -= (strlen(argv[argv_len]) + 1);
		memcpy((void *)stack_but_in_bytes, argv[argv_len],
			   strlen(argv[argv_len]) + 1);
	}

	stack = (uintptr_t *)stack_but_in_bytes;
	address_difference =
		(uintptr_t)(hyperspace + stack_size) - (uintptr_t)stack;

	uintptr_t addr_to_arg = (stack_base + stack_size) - address_difference;

	stack = (uintptr_t *)ALIGN_DOWN((uintptr_t)stack, 16);
	if (((argv_len + envp_len + 1) & 1) != 0)
		stack--;

	*(--stack) = 0;
	*(--stack) = 0;
	stack -= 2;
	stack[0] = 23; // AT_SECURE
	stack[1] = 0;
	stack -= 2;
	stack[0] = 9;
	stack[1] = auxv->at_entry;
	stack -= 2;
	stack[0] = 3;
	stack[1] = auxv->at_phdr;
	stack -= 2;
	stack[0] = 4;
	stack[1] = auxv->at_phent;
	stack -= 2;
	stack[0] = 5;
	stack[1] = auxv->at_phnum;

	*(--stack) = 0;

	stack -= envp_len;

	uint64_t offset = 0;
	for (int i = envp_len - 1; i >= 0; i--) {
		if (i != envp_len - 1) {
			offset += strlen(envp[i + 1]) + 1;
		}
		stack[i] = addr_to_env + offset;
	}

	*(--stack) = 0;

	stack -= argv_len;

	offset = 0;
	for (int i = argv_len - 1; i >= 0; i--) {
		if (i != argv_len - 1) {
			offset += strlen(argv[i + 1]) + 1;
		}
		stack[i] = addr_to_arg + offset;
	}

	*(--stack) = argv_len;

	address_difference =
		(uintptr_t)(hyperspace + stack_size) - (uintptr_t)stack;

	*sp = (stack_base + stack_size) - address_difference;

	pa_unmap_hyperspace(range->anon_backing->pages, (uintptr_t)hyperspace);

	return 0;
}
