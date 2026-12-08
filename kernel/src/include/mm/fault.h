#ifndef FAULT_H
#define FAULT_H

#include <mm/virt.h>

#define FAULT_TYPE_READ (1 << 0)
#define FAULT_TYPE_WRITE (1 << 1)

int fault_handle(uintptr_t addr, int fault_type);

#endif
