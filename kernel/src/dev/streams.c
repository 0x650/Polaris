#include <dev/streams.h>
#include <errno.h>
#include <klibc/mem.h>
#include <vfs/devtmpfs.h>
#include <vfs/resource.h>

static ssize_t null_read(struct resource *this, struct resource_handle *handle,
						 void *buffer, size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)buffer;
	(void)length;
	(void)offset;

	return 0;
}

static ssize_t null_write(struct resource *this, struct resource_handle *handle,
						  const void *buffer, size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)buffer;
	(void)length;
	(void)offset;

	return length;
}

static ssize_t zero_read(struct resource *this, struct resource_handle *handle,
						 void *buffer, size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)offset;

	memzero(buffer, length);

	return length;
}

static ssize_t zero_write(struct resource *this, struct resource_handle *handle,
						  const void *buffer, size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)length;
	(void)offset;
	(void)buffer;

	return length;
}

static ssize_t full_read(struct resource *this, struct resource_handle *handle,
						 void *buffer, size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)offset;

	memzero(buffer, length);

	return length;
}

static ssize_t full_write(struct resource *this, struct resource_handle *handle,
						  const void *buffer, size_t length, off_t offset) {
	(void)this;
	(void)handle;
	(void)buffer;
	(void)length;
	(void)offset;

	return -ENOSPC;
}

void streams_init(void) {
	struct resource *null_dev =
		resource_create(sizeof(struct resource), 'LLUN');
	null_dev->ops.write = null_write;
	null_dev->ops.read = null_read;

	null_dev->stat.st_size = 0;
	null_dev->stat.st_blocks = 0;
	null_dev->stat.st_blksize = 4096;

	devtmpfs_add_device(null_dev, "null", NULL);
	resource_unref(null_dev);

	struct resource *zero_dev =
		resource_create(sizeof(struct resource), 'OREZ');
	zero_dev->ops.write = zero_write;
	zero_dev->ops.read = zero_read;

	zero_dev->stat.st_size = 0;
	zero_dev->stat.st_blocks = 0;
	zero_dev->stat.st_blksize = 4096;

	devtmpfs_add_device(zero_dev, "zero", NULL);
	resource_unref(zero_dev);

	struct resource *full_dev =
		resource_create(sizeof(struct resource), 'LLUF');
	full_dev->ops.write = full_write;
	full_dev->ops.read = full_read;

	full_dev->stat.st_size = 0;
	full_dev->stat.st_blocks = 0;
	full_dev->stat.st_blksize = 4096;
	devtmpfs_add_device(full_dev, "full", NULL);
	resource_unref(full_dev);
}
