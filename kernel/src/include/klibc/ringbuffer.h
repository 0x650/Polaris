#ifndef RINGBUFFER_H
#define RINGBUFFER_H

#include <sched/event.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ringbuffer {
	uint8_t *buffer;
	size_t length;
	size_t used;
	uintptr_t write_ptr;
	uintptr_t read_ptr;
};

bool ringbuffer_is_empty(struct ringbuffer *rb);
bool ringbuffer_is_full(struct ringbuffer *rb);

size_t ringbuffer_write(struct ringbuffer *rb, const void *data, size_t len);
size_t ringbuffer_read(struct ringbuffer *rb, void *data, size_t len);

#endif
