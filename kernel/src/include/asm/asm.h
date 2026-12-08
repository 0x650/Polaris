#ifndef ASM_H
#define ASM_H

#include <stdbool.h>

void halt(void);
void cli(void);
void sti(void);
void pause(void);
void nop(void);
void dbgbrk(void);

bool int_state(void);
bool int_toggle(bool state);

#endif
