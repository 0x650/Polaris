#include <errno.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>
#include <stddef.h>

#if defined(__x86_64__)
#define ELF_CLASS_CHECK ELFCLASS64
#define ELF_MACHINE_CHECK EM_X86_64
#endif

struct symbol_address {
	uintptr_t address;
	char *name;
};

static struct symbol_address *kernel_symbols = NULL;
static size_t kernel_symbols_count = 0;

void elf_init_kernel_symbols(void *kernel_binary) {
	Elf64_Ehdr *ehdr = (Elf64_Ehdr *)kernel_binary;

	Elf64_Shdr *elf_section_headers =
		(Elf64_Shdr *)(((uintptr_t)kernel_binary) + ehdr->e_shoff);

	Elf64_Shdr *symtab = NULL;
	char *strtab = NULL;

	for (int i = 0; i < ehdr->e_shnum; i++) {
		if (elf_section_headers[i].sh_type == SHT_SYMTAB) {
			symtab = &elf_section_headers[i];
			strtab = (char *)((uintptr_t)kernel_binary +
							  elf_section_headers[symtab->sh_link].sh_offset);
			break;
		}
	}

	if (symtab == NULL) {
		return;
	}

	Elf64_Sym *sym_entries =
		(Elf64_Sym *)((uintptr_t)kernel_binary + symtab->sh_offset);
	size_t num_symbols = symtab->sh_size / symtab->sh_entsize;

	kernel_symbols =
		kmalloc(sizeof(struct symbol_address) * num_symbols, ' MYS');

	if (kernel_symbols == NULL) {
		return;
	}

	for (size_t i = 0; i < num_symbols; i++) {
		if ((ELF64_ST_TYPE(sym_entries[i].st_info) == STT_OBJECT) &&
			ELF64_ST_BIND(sym_entries[i].st_info) == STB_GLOBAL) {
			if (((uint64_t)strtab + sym_entries[i].st_name)) {
				kernel_symbols[kernel_symbols_count].address =
					sym_entries[i].st_value;
				kernel_symbols[kernel_symbols_count++].name =
					(char *)((uint64_t)strtab + sym_entries[i].st_name);
			}
		}
		if ((ELF64_ST_TYPE(sym_entries[i].st_info) == STT_FUNC) &&
			ELF64_ST_BIND(sym_entries[i].st_info) == STB_GLOBAL) {

			// We need a better hash function for the addresses since there
			// are hash collisions. For now we are using this slow way.
			if (((uint64_t)strtab + sym_entries[i].st_name)) {
				kernel_symbols[kernel_symbols_count].address =
					sym_entries[i].st_value;
				kernel_symbols[kernel_symbols_count++].name =
					(char *)((uint64_t)strtab + sym_entries[i].st_name);
			}
		}
	}
}

const char *elf_get_kernel_symbol_name_from_address(uint64_t address,
													uint64_t *offset_out) {
	if (kernel_symbols == NULL) {
		if (offset_out)
			*offset_out = 0;
		return NULL;
	}

	if (address < KERNEL_BASE) {
		return NULL;
	}

	address -= KERNEL_BASE;
	address += 0xffffffff80000000;

	size_t best = SIZE_MAX;
	uint64_t best_diff = UINT64_MAX;

	for (size_t i = 0; i < kernel_symbols_count; i++) {
		uint64_t fn_addr = kernel_symbols[i].address;
		if (fn_addr <= address) {
			uint64_t diff = address - fn_addr;
			if (diff < best_diff) {
				best_diff = diff;
				best = i;
			}
		}
	}

	if (best == SIZE_MAX) {
		if (offset_out)
			*offset_out = 0;
		return "UNKNOWN";
	}

	if (offset_out)
		*offset_out = best_diff;
	return kernel_symbols[best].name;
}

int elf_load_user_binary(struct address_space *address_space,
						 struct resource *res, struct auxval *auxv,
						 uintptr_t load_base, const char **ld_path) {
	if (ld_path == NULL || auxv == NULL) {
		return -EFAULT;
	}

	Elf64_Ehdr header = {0};

	ssize_t ret = res->ops.read(res, NULL, &header, sizeof(header), 0);
	if (ret < 0) {
		return ret;
	}

	if (memcmp(header.e_ident, ELFMAG, SELFMAG) != 0) {
		return -EINVAL;
	}

	if (header.e_ident[EI_CLASS] != ELF_CLASS_CHECK ||
		header.e_ident[EI_DATA] != ELFDATA2LSB ||
		header.e_ident[EI_OSABI] != 0 ||
		header.e_machine != ELF_MACHINE_CHECK) {
		return -ENOTSUP;
	}

	for (size_t i = 0; i < header.e_phnum; i++) {
		Elf64_Phdr phdr = {0};
		if ((ret = res->ops.read(res, NULL, &phdr, sizeof(phdr),
								 header.e_phoff + i * header.e_phentsize)) <
			0) {
			goto fail;
		}
		switch (phdr.p_type) {
			case PT_PHDR:
				auxv->at_phdr = phdr.p_vaddr + load_base;
				break;
			case PT_INTERP: {
				char *path = kmalloc(phdr.p_filesz + 1, 'DLFE');
				if (path == NULL) {
					ret = -ENOMEM;
					goto fail;
				}

				if ((ret = res->ops.read(res, NULL, path, phdr.p_filesz,
										 phdr.p_offset)) < 0) {
					kfree(ld_path, 'DLFE');
					goto fail;
				}

				path[phdr.p_filesz] = '\0';
				*ld_path = path;

				break;
			}
			case PT_LOAD: {
				int prot = PROT_READ;
				if (phdr.p_flags & PF_W) {
					prot |= PROT_WRITE;
				}
				if (phdr.p_flags & PF_X) {
					prot |= PROT_EXEC;
				}

				uintptr_t seg_vaddr = phdr.p_vaddr + load_base;
				size_t misalign = seg_vaddr & (PAGE_SIZE - 1);
				uintptr_t map_addr = ALIGN_DOWN(seg_vaddr, PAGE_SIZE);
				size_t page_count =
					DIV_ROUNDUP(phdr.p_memsz + misalign, PAGE_SIZE);

				if ((ret = mmap_map_anon_range(address_space, map_addr,
											   page_count << PAGE_SHIFT, prot,
											   MAP_PRIVATE, true)) < 0) {
					goto fail;
				}

				struct mmap_mapped_range *range =
					mmap_find_range(address_space, map_addr);
				if (range == NULL || range->anon_backing == NULL) {
					ret = -ENOMEM;
					goto fail;
				}

				void *hyperspace =
					pa_map_in_hyperspace(range->anon_backing->pages);
				if (hyperspace == NULL) {
					ret = -ENOMEM;
					goto fail;
				}

				if ((ret = res->ops.read(res, NULL,
										 (uint8_t *)hyperspace + misalign,
										 phdr.p_filesz, phdr.p_offset)) < 0) {
					pa_unmap_hyperspace(range->anon_backing->pages,
										(uintptr_t)hyperspace);
					goto fail;
				}

				pa_unmap_hyperspace(range->anon_backing->pages,
									(uintptr_t)hyperspace);
				break;
			}
			default:
				break;
		}
	}

	auxv->at_entry = header.e_entry + load_base;
	auxv->at_phent = header.e_phentsize;
	auxv->at_phnum = header.e_phnum;

	return 0;

fail:
	if (*ld_path != NULL) {
		kfree(*ld_path, 'DLFE');
		*ld_path = NULL;
	}

	return ret;
}
