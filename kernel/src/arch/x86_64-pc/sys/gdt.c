#include <sys/gdt.h>

void gdt_reload(void);
void tss_reload(void);

void gdt_load(struct gdt_ptr *gdt_ptr) {
	asm volatile("lgdt %0" : : "m"(*gdt_ptr) : "memory");
	gdt_reload();
	tss_reload();
}
