#include <klibc/mem.h>
#include <klibc/misc.h>
#include <klibc/ringbuffer.h>

bool ringbuffer_is_empty(struct ringbuffer *rb) {
	return rb->used == 0;
}

bool ringbuffer_is_full(struct ringbuffer *rb) {
	return rb->used == rb->length;
}

static size_t ringbuffer_free_space(struct ringbuffer *rb) {
	return rb->length - rb->used;
}

static size_t write_chunk(struct ringbuffer *rb, size_t len) {
	return MIN(len, MIN(ringbuffer_free_space(rb), rb->length - rb->write_ptr));
}

static size_t read_chunk(struct ringbuffer *rb, size_t len) {
	return MIN(len, MIN(rb->used, rb->length - rb->read_ptr));
}

size_t ringbuffer_write(struct ringbuffer *rb, const void *data, size_t len) {
	if (rb->length == 0 || len == 0) {
		return 0;
	}

	size_t done = 0;
	size_t chunk;
	while ((chunk = write_chunk(rb, len - done)) > 0) {
		memcpy((uint8_t *)rb->buffer + rb->write_ptr,
			   (const uint8_t *)data + done, chunk);
		rb->used += chunk;
		rb->write_ptr += chunk;
		if (rb->write_ptr == rb->length) {
			rb->write_ptr = 0;
		}
		done += chunk;
	}
	return done;
}

size_t ringbuffer_read(struct ringbuffer *rb, void *data, size_t len) {
	if (rb->length == 0 || len == 0) {
		return 0;
	}

	size_t done = 0;
	size_t chunk;
	while ((chunk = read_chunk(rb, len - done)) > 0) {
		memcpy((uint8_t *)data + done,
			   (const uint8_t *)rb->buffer + rb->read_ptr, chunk);
		rb->used -= chunk;
		rb->read_ptr += chunk;
		if (rb->read_ptr == rb->length) {
			rb->read_ptr = 0;
		}
		done += chunk;
	}
	return done;
}
