#include <debug/debug.h>
#include <errno.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>
#include <mm/pa.h>
#include <stddef.h>
#include <vfs/vfs.h>

#if defined(__x86_64__)
#define ELF_CLASS_CHECK ELFCLASS64
#define ELF_MACHINE_CHECK EM_X86_64
#endif

static struct symbol_address *kernel_symbols = NULL;
static size_t kernel_symbols_count = 0;

static struct mutex module_lock = {0};
llist_t loaded_modules = {0};

static uintptr_t module_load_base = VIRT_DRIVER_LOAD_ADDRESS;

void elf_init_kernel_symbols(void *kernel_binary) {
	Elf64_Ehdr *ehdr = kernel_binary;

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

			if (((uint64_t)strtab + sym_entries[i].st_name)) {
				kernel_symbols[kernel_symbols_count].address =
					sym_entries[i].st_value;
				kernel_symbols[kernel_symbols_count++].name =
					(char *)((uint64_t)strtab + sym_entries[i].st_name);
			}
		}
	}
}

static const char *
symbol_table_name_from_address(struct symbol_address *symbol_table,
							   size_t symbols_count, uint64_t address,
							   uint64_t *offset_out) {
	size_t best = SIZE_MAX;
	uint64_t best_diff = UINT64_MAX;

	for (size_t i = 0; i < symbols_count; i++) {
		uint64_t fn_addr = symbol_table[i].address;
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
	return symbol_table[best].name;
}

static void *symbol_table_address_from_name(struct symbol_address *symbol_table,
											size_t symbols_count,
											const char *name) {
	for (size_t i = 0; i < symbols_count; i++) {
		char *symbol_name = symbol_table[i].name;
		if (strcmp(symbol_name, name) == 0) {
			return (void *)symbol_table[i].address;
		}
	}
	return NULL;
}

const char *elf_get_kernel_symbol_name_from_address(uintptr_t address,
													uint64_t *offset_out,
													char **module_name) {
	if (kernel_symbols == NULL) {
		if (offset_out)
			*offset_out = 0;
		return NULL;
	}

	if (address < KERNEL_BASE) {
		if (address >= VIRT_DRIVER_LOAD_ADDRESS) {
			struct loaded_module *best_match_module = NULL;
			uint64_t current_offset = UINT64_MAX;
			LLIST_FOR_EACH_SAFE(loaded_modules, current, next) {
				struct loaded_module *module =
					CONTAINER_OF(current, struct loaded_module, l_link);
				uint64_t offset = 0;
				symbol_table_name_from_address(
					module->symbols, module->symbol_count, address, &offset);
				if (offset < current_offset) {
					current_offset = offset;
					best_match_module = module;
				}
			}

			if (module_name != NULL) {
				*module_name = best_match_module->name;
			}

			return symbol_table_name_from_address(
				best_match_module->symbols, best_match_module->symbol_count,
				address, offset_out);
		}
		if (offset_out)
			*offset_out = 0;
		return NULL;
	}

	address -= KERNEL_BASE;
	address += 0xffffffff80000000;

	if (module_name != NULL) {
		*module_name = "kernel";
	}

	return symbol_table_name_from_address(kernel_symbols, kernel_symbols_count,
										  address, offset_out);
}

void *elf_get_kernel_symbol_address_from_name(const char *name) {
	void *addr = symbol_table_address_from_name(kernel_symbols,
												kernel_symbols_count, name);

	if (addr != NULL) {
		return addr;
	}

	LLIST_FOR_EACH_SAFE(loaded_modules, current, next) {
		struct loaded_module *module =
			CONTAINER_OF(current, struct loaded_module, l_link);

		if ((addr = symbol_table_address_from_name(
				 module->symbols, module->symbol_count, name)) != NULL) {
			break;
		}
	}

	return addr;
}

int elf_unload_kernel_module(const char *name) {
	struct loaded_module *target_module = NULL;

	mutex_acquire(&module_lock);

	LLIST_FOR_EACH_SAFE(loaded_modules, current, next) {
		struct loaded_module *module =
			CONTAINER_OF(current, struct loaded_module, l_link);

		if (strcmp(name, module->name) == 0) {
			llist_node_delete(&loaded_modules, current);
			target_module = module;
			break;
		}
	}

	mutex_release(&module_lock);

	if (target_module == NULL) {
		return -ESRCH;
	}

	if (target_module->exit == NULL) {
		return -ENOTSUP;
	}

	target_module->exit(target_module);

	kfree(target_module->symbols, 'MYSM');
	pa_destroy(target_module->pages, true);
	kfree(target_module, 'DOML');

	return 0;
}

int elf_load_kernel_module(const char *path) {
	struct resource_handle *handle = NULL;
	ssize_t ret = vfs_open(vfs_root, vfs_root, path, O_RDONLY, 0, &handle);
	if (ret < 0) {
		goto fail;
	}

	struct loaded_module *module =
		kmalloc(sizeof(struct loaded_module), 'DOML');
	if (module == NULL) {
		goto fail;
	}
	memzero(module, sizeof(struct loaded_module));
	module->name = vfs_get_name_from_path(path);

	struct resource *res = handle->res;
	Elf64_Ehdr header = {0};
	Elf64_Shdr *shdrs = NULL;

	ret = res->ops.read(res, NULL, &header, sizeof(header), 0);
	if (ret < 0) {
		goto fail;
	}

	if (memcmp(header.e_ident, ELFMAG, SELFMAG) != 0) {
		ret = -ENOEXEC;
		goto fail;
	}

	if (header.e_ident[EI_CLASS] != ELF_CLASS_CHECK ||
		header.e_ident[EI_DATA] != ELFDATA2LSB ||
		header.e_ident[EI_OSABI] != 0 ||
		header.e_machine != ELF_MACHINE_CHECK || header.e_type != ET_REL ||
		header.e_shentsize != sizeof(Elf64_Shdr) || header.e_shnum == 0) {
		ret = -ENOTSUP;
		goto fail;
	}

	size_t shdrs_size = header.e_shnum * sizeof(Elf64_Shdr);
	shdrs = kmalloc(shdrs_size, ' FLE');
	if (shdrs == NULL) {
		ret = -ENOMEM;
		goto fail;
	}

	ret = res->ops.read(res, NULL, shdrs, shdrs_size, header.e_shoff);
	if (ret < 0) {
		goto fail;
	}

	size_t total_size = 0;
	for (size_t i = 0; i < header.e_shnum; i++) {
		if ((shdrs[i].sh_flags & SHF_ALLOC) && shdrs[i].sh_size > 0) {
			total_size += ALIGN_UP(shdrs[i].sh_size, PAGE_SIZE);
		}
	}

	if (total_size == 0) {
		ret = -ENOEXEC;
		goto fail;
	}

	mutex_acquire(&module_lock);

	module->load_base = module_load_base;
	module->length = total_size;
	module_load_base += total_size;

	mutex_release(&module_lock);

	module->pages = pa_new();

	mutex_acquire(&kernel_address_space.lock);
	for (size_t i = 0; i < total_size; i += PAGE_SIZE) {
		uint64_t page = phys_alloc(PAGE_USAGE_KERNEL_MODULE);
		if (page == 0) {
			ret = -ENOMEM;
			goto fail;
		}

		struct page *p = phys_addr_to_page(page);
		pa_add_page_for_index(module->pages, i, p);
		virt_map_page(kernel_address_space.directory_base,
					  module->load_base + i, page,
					  PT_FLAG_WRITE | PT_FLAG_PRESENT, false);
	}
	mutex_release(&kernel_address_space.lock);

	uintptr_t ptr = module->load_base;

	for (size_t index = 0; index < header.e_shnum; index++) {
		Elf64_Shdr *section = &shdrs[index];

		// If this section should allocate memory and is bigger than 0
		if ((section->sh_flags & SHF_ALLOC) && section->sh_size > 0) {
			void *mem = (void *)ptr;
			if (section->sh_type == SHT_PROGBITS) {
				res->ops.read(res, NULL, mem, section->sh_size,
							  section->sh_offset);
			} else if (section->sh_type == SHT_NOBITS) {
				memzero(mem, section->sh_size);
			}
			section->sh_addr = (uintptr_t)mem;

			ptr += section->sh_size;
		}

		// Load symbol and string tables from the file
		if (section->sh_type == SHT_SYMTAB || section->sh_type == SHT_STRTAB) {
			Elf64_Sym *table = kmalloc(section->sh_size, 'LBAT');
			if (table == NULL) {
				ret = -ENOMEM;
				goto fail;
			}

			res->ops.read(res, NULL, table, section->sh_size,
						  section->sh_offset);

			section->sh_addr = (uintptr_t)table;
		}
	}

	for (size_t index = 0; index < header.e_shnum; index++) {
		Elf64_Shdr *section = &shdrs[index];

		if (section->sh_type == SHT_RELA) {
			size_t entry_count = section->sh_size / section->sh_entsize;
			if (section->sh_entsize != sizeof(Elf64_Rela)) {
				ret = -EINVAL;
				goto fail;
			}

			// Load relocation entries from the file
			Elf64_Rela *entries = kmalloc(section->sh_size, 'RTNE');
			res->ops.read(res, NULL, entries, section->sh_size,
						  section->sh_offset);
			section->sh_addr = (uintptr_t)entries;

			// Locate the section we are relocating
			Elf64_Shdr *relocation_section =
				(Elf64_Shdr *)(shdrs + section->sh_info);
			char *relocation_section_data = (char *)relocation_section->sh_addr;

			// Locate the symbol table for this relocation table
			Elf64_Shdr *section_symbol_table = (shdrs + section->sh_link);
			Elf64_Sym *symbol_table =
				(Elf64_Sym *)(section_symbol_table->sh_addr);

			// Locate the string table for the symbol table
			Elf64_Shdr *section_string_table =
				(shdrs + section_symbol_table->sh_link);
			char *string_table = (char *)(section_string_table->sh_addr);

			// Relocate all the entries
			for (size_t entry_ind = 0; entry_ind < entry_count; entry_ind++) {
				Elf64_Rela *entry = (entries + entry_ind);

				// Find the symbol for this entry
				Elf64_Sym *symbol = (symbol_table + ELF64_R_SYM(entry->r_info));
				char *symbol_name = (string_table + symbol->st_name);

				if (ELF64_R_TYPE(entry->r_info) == 1) {
					// Determine the offset in the section
					uintptr_t *location =
						(uintptr_t *)((uintptr_t)relocation_section_data +
									  entry->r_offset);

					// Check that the symbol is defined in this file
					if (symbol->st_shndx > 0) {
						// Calculate the location of the symbol
						Elf64_Shdr *symbol_section = (shdrs + symbol->st_shndx);
						uint64_t symbol_value = symbol_section->sh_addr +
												symbol->st_value +
												entry->r_addend;

						// Store the location
						*location = symbol_value;
					} else {
						*location =
							(uintptr_t)elf_get_kernel_symbol_address_from_name(
								symbol_name);
						if (*location == 0) {
							ret = -EINVAL;
							kprintf("Failed to find symbol %s\r\n",
									symbol_name);
							goto fail;
						}
					}
				} else {
					ret = -EINVAL;
					kprintf("What the fuck?\r\n");
					goto fail;
				}
			}
		}
	}

	for (size_t index = 0; index < header.e_shnum; index++) {
		Elf64_Shdr *section = &shdrs[index];

		// Look in all symbol tables for the driver_entry function
		if (section->sh_type == SHT_SYMTAB) {
			Elf64_Sym *symbol_table = (Elf64_Sym *)section->sh_addr;

			// Find the string table for this symbol table
			Elf64_Shdr *section_string_table = (shdrs + section->sh_link);
			char *string_table = (char *)(section_string_table->sh_addr);

			size_t symbol_count = section->sh_size / section->sh_entsize;

			module->symbol_count = symbol_count;
			module->symbols =
				kmalloc(sizeof(struct symbol_address) * symbol_count, 'MYSM');
			if (module->symbols == NULL) {
				ret = -ENOMEM;
				goto fail;
			}

			for (size_t i = 0; i < symbol_count; i++) {
				// Get the symbol from the table
				Elf64_Sym *symbol = (symbol_table + i);
				char *symbol_name = (string_table + symbol->st_name);
				Elf64_Shdr *symbol_section = (shdrs + symbol->st_shndx);

				module->symbols[i].name = symbol_name;
				module->symbols[i].address =
					(uintptr_t)(symbol_section->sh_addr + symbol->st_value);

				// Check if it is the driver_entry symbol
				if (strcmp("driver_entry", symbol_name) == 0 &&
					((symbol->st_info >> 4) & 0xf) == 1 &&
					(symbol_section->sh_flags & 4)) {
					module->entry =
						(void *)(symbol_section->sh_addr + symbol->st_value);
				}
			}
		}
	}

	if (module->entry == NULL) {
		ret = -ENOEXEC;
		goto fail;
	}

	mutex_acquire(&module_lock);
	llist_push_back(&loaded_modules, &module->l_link);
	mutex_release(&module_lock);

	return module->entry(module);

fail:
	if (handle != NULL) {
		vfs_close(handle);
	}

	if (module != NULL) {
		if (module->symbols != NULL) {
			kfree(module->symbols, 'MYSM');
		}
		if (module->pages != NULL) {
			pa_destroy(module->pages, true);
		}
		kfree(module, 'DOML');
	}

	return (int)ret;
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
		return -ENOEXEC;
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
