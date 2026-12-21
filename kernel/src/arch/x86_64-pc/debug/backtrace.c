#include <debug/debug.h>
#include <klibc/elf.h>
#include <klibc/printf.h>
#include <mm/virt.h>

void backtrace(uintptr_t ip, uintptr_t bp) {
	if (ip == 0 || bp == 0) {
		return;
	}

	uint64_t f_off = 0;
	const char *f =
		elf_get_kernel_symbol_name_from_address((uint64_t)ip, &f_off);

	if (f != NULL) {
		printf_("Crashed at %p: <%s+%lx>\r\n", ip, f, f_off);
	} else {
		printf_("Crashed at %p\r\n", ip);
	}

	uintptr_t *rbp = (uintptr_t *)bp;

	if (rbp == NULL)
		asm volatile("mov %%rbp, %0" : "=g"(rbp)::"memory");

	if (rbp == NULL || (uintptr_t)rbp < MEM_PHYS_OFFSET)
		return;

	printf_("Stack trace:\r\n");
	for (;;) {
		uintptr_t *old_rbp = (uintptr_t *)rbp[0];
		uintptr_t *rip = (uintptr_t *)rbp[1];

		if (rip == NULL || old_rbp == NULL ||
			((uintptr_t)rip) < MEM_PHYS_OFFSET)
			break;

		f = elf_get_kernel_symbol_name_from_address((uint64_t)rip, &f_off);
		if (f != NULL) {
			printf_("\t%p: <%s+%lx>\r\n", rip, f, f_off);
		} else {
			printf_("\t%p\r\n", rip);
		}

		rbp = old_rbp;
	}

	printf_("Kernel base: %p Mem phys base: %p\r\n", KERNEL_BASE,
			MEM_PHYS_OFFSET);
}
