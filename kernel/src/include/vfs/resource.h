#ifndef RESOURCE_H
#define RESOURCE_H

#if defined(__polaris__)
#include <abi-bits/fcntl.h>
#include <abi-bits/seek-whence.h>
#elif defined(__linux__)
#include <fcntl.h>
#else
#error "Fix this"
#endif
#include <locks/mutex.h>
#include <mm/pa.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif

#define FILE_CREATION_FLAGS_MASK \
	(O_CREAT | O_DIRECTORY | O_EXCL | O_NOCTTY | O_NOFOLLOW | O_TRUNC)
#define FILE_DESCRIPTOR_FLAGS_MASK (O_CLOEXEC)
#define FILE_STATUS_FLAGS_MASK \
	(~(FILE_CREATION_FLAGS_MASK | FILE_DESCRIPTOR_FLAGS_MASK))

struct vfs_node;
struct resource;
struct resource_handle;
struct poll_table;

struct resource_ops {
	int (*open)(struct vfs_node *, struct resource_handle *);
	void (*clone)(struct resource_handle *);
	int (*close)(struct resource_handle *);
	void (*destroy)(struct resource *);

	ssize_t (*read)(struct resource *, struct resource_handle *, void *, size_t,
					off_t);
	ssize_t (*write)(struct resource *, struct resource_handle *, const void *,
					 size_t, off_t);
	int (*ioctl)(struct resource *, struct resource_handle *, uint64_t,
				 uintptr_t);
	int (*truncate)(struct resource *, off_t);

	ssize_t (*readlink)(struct resource *res, char *buf, size_t size);

	short (*poll)(struct resource *res, struct poll_table *table, short events);

	struct page *(*get_page)(struct resource *res, int flags, size_t page_idx);
	int (*read_page)(struct resource *res, struct page *page, size_t page_idx);
	int (*write_page)(struct resource *res, struct page *page, size_t page_idx);
};

struct resource_page_cache {
	struct page_array *pages;
	size_t dirty_page_count;
	llist_t dirty_pages;
};

struct resource {
	struct mutex lock;

	struct vfs_node *node;

	struct resource_page_cache pc;

	struct resource_ops ops;
	int status;

	size_t refcount;
	uint32_t tag;

	struct stat stat;

	bool is_dirty;
	llist_node_t d_links;
};

struct resource_handle {
	struct resource *res;
	struct vfs_node *node;
	off_t position;
	int flags;
};

int resource_stub_ioctl(struct resource *this, struct resource_handle *handle,
						uint64_t op, uintptr_t arg);

void *resource_create(size_t length, uint32_t tag);
void resource_ref(struct resource *res);
void resource_unref(struct resource *res);
dev_t resource_create_dev_id(void);

#endif
