#include <debug/debug.h>
#include <debug/e9.h>
#include <dev/fb.h>
#include <io/ports.h>

void e9_puts(char *s) {
	while (*s) {
		outb(0xe9, *s++);
	}
}

void e9_putchar(char c) {
	outb(0xe9, c);
}

void putchar_(char c) {
	e9_putchar(c);

	if (__atomic_load_n(&print_to_fb, __ATOMIC_SEQ_CST)) {
		fb_putchar(c);
	}
}
