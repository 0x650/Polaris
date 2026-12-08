#ifndef IDT_H
#define IDT_H

#include <stddef.h>
#include <stdint.h>

void idt_set_gate(size_t vec, void *handler, uint8_t ist);
void idt_reload(void);

#endif
