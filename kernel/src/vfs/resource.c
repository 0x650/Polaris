#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <stdatomic.h>
#include <sys/types.h>
#include <termios.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

static ssize_t resource_stub_read(struct resource *this,
								  struct resource_handle *handle, void *buffer,
								  size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)buffer;
	(void)length;
	(void)offset;

	return -ENOSYS;
}

static ssize_t resource_stub_write(struct resource *this,
								   struct resource_handle *handle,
								   const void *buffer, size_t length,
								   off_t offset) {
	(void)this;
	(void)handle;
	(void)buffer;
	(void)length;
	(void)offset;

	return -ENOSYS;
}

int resource_stub_ioctl(struct resource *this, struct resource_handle *handle,
						uint64_t op, uintptr_t arg) {
	(void)this;
	(void)handle;
	(void)op;
	(void)arg;

	switch (op) {
		case TCGETS:
		case TCSETS:
		case TIOCSCTTY:
		case TIOCGWINSZ:
			return -ENOTTY;
	}

	return -EINVAL;
}

void *resource_create(size_t length, uint32_t tag) {
	if (length < sizeof(struct resource)) {
		return NULL;
	}
	struct resource *res = kmalloc(length, tag);
	if (res != NULL) {
		memzero(res, length);
		res->refcount = 1;
		res->tag = tag;
		res->ops.read = resource_stub_read;
		res->ops.write = resource_stub_write;
		res->ops.ioctl = resource_stub_ioctl;
	}
	return res;
}

void resource_ref(struct resource *res) {
	if (res == NULL) {
		return;
	}
	__atomic_add_fetch(&res->refcount, 1, __ATOMIC_SEQ_CST);
}

void resource_unref(struct resource *res) {
	if (res == NULL) {
		return;
	}
	if (__atomic_sub_fetch(&res->refcount, 1, __ATOMIC_SEQ_CST) == 0) {
		uint32_t tag = res->tag;
		if (res->ops.destroy != NULL) {
			res->ops.destroy(res);
		}
		kfree(res, tag);
	}
}

static dev_t current_dev_id = 0;

dev_t resource_create_dev_id(void) {
	return __atomic_add_fetch(&current_dev_id, 1, __ATOMIC_SEQ_CST);
}
