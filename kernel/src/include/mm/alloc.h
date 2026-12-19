#ifndef ALLOC_H
#define ALLOC_H

#include <stddef.h>
#include <stdint.h>

void *kmalloc(size_t size, uint32_t tag);
void kfree(void *ptr, uint32_t tag);
void *krealloc(void *ptr, size_t new_size);
void *kaalloc(size_t size, size_t alignment, uint32_t tag);
void kafree(void *ptr, size_t alignment, uint32_t tag);

#endif
