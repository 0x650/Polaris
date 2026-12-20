#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/phys.h>
#include <mm/virt.h>
#include <sched/timer.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <vfs/pc.h>
#include <vfs/resource.h>
#include <vfs/tmpfs.h>
#include <vfs/vfs.h>

struct tmpfs_filesystem {
	struct vfs_filesystem fs;
	dev_t dev_id;
	ino_t next_ino;
};

struct tmpfs_resource {
	struct resource res;
	char *symlink_target;
};

static ssize_t tmpfs_read(struct resource *this, struct resource_handle *handle,
						  void *buffer, size_t length, off_t offset) {
	(void)handle;

	if (offset < 0) {
		return -EINVAL;
	}

	struct tmpfs_resource *tmp = (struct tmpfs_resource *)this;
	mutex_acquire(&this->lock);

	if ((size_t)offset >= (size_t)this->stat.st_size) {
		mutex_release(&this->lock);
		return 0;
	}

	size_t available = (size_t)this->stat.st_size - (size_t)offset;
	size_t to_read = length < available ? length : available;
	size_t remaining = to_read;
	size_t cur_off = (size_t)offset;
	uint8_t *dst = (uint8_t *)buffer;

	while (remaining > 0) {
		size_t page_idx = cur_off >> PAGE_SHIFT;
		size_t page_off = cur_off & (PAGE_SIZE - 1);
		size_t chunk = PAGE_SIZE - page_off;
		if (chunk > remaining) {
			chunk = remaining;
		}

		struct page *p = pc_get_page(this, page_idx, false);
		if (p == NULL) {
			memzero(dst, chunk);
		} else {
			uint8_t *src = (uint8_t *)virt_phys_to_virt(p->page_frame_number
														<< PAGE_SHIFT);
			memcpy(dst, src + page_off, chunk);
		}

		dst += chunk;
		cur_off += chunk;
		remaining -= chunk;
	}

	mutex_release(&this->lock);
	return (ssize_t)to_read;
}

static ssize_t tmpfs_write(struct resource *this,
						   struct resource_handle *handle, const void *buffer,
						   size_t length, off_t offset) {
	(void)handle;
	if (offset < 0) {
		return -EINVAL;
	}

	struct tmpfs_resource *tmp = (struct tmpfs_resource *)this;
	mutex_acquire(&this->lock);

	size_t remaining = length;
	size_t cur_off = (size_t)offset;
	const uint8_t *src = (const uint8_t *)buffer;
	size_t written = 0;

	while (remaining > 0) {
		size_t page_idx = cur_off >> PAGE_SHIFT;
		size_t page_off = cur_off & (PAGE_SIZE - 1);
		size_t chunk = PAGE_SIZE - page_off;
		if (chunk > remaining) {
			chunk = remaining;
		}

		struct page *p = pc_get_page(this, page_idx, true);
		if (p == NULL) {
			mutex_release(&this->lock);
			return -ENOMEM;
		}

		uint8_t *dst = virt_phys_to_virt(p->page_frame_number << PAGE_SHIFT);
		memcpy(dst + page_off, src, chunk);

		src += chunk;
		cur_off += chunk;
		remaining -= chunk;
		written += chunk;
	}

	if (cur_off > (size_t)this->stat.st_size) {
		this->stat.st_size = (off_t)cur_off;
	}
	this->stat.st_blocks = (blkcnt_t)tmp->res.pc.pages->page_count;

	mutex_release(&this->lock);
	return (ssize_t)written;
}

static ssize_t tmpfs_readlink(struct resource *this, char *buf, size_t size) {
	struct tmpfs_resource *tmp = (struct tmpfs_resource *)this;
	if (tmp->symlink_target == NULL) {
		return -EINVAL;
	}

	size_t len = strlen(tmp->symlink_target);
	size_t to_copy = len < size ? len : size;
	memcpy(buf, tmp->symlink_target, to_copy);
	return (ssize_t)to_copy;
}

static struct page *tmpfs_get_page(struct resource *this, int flags,
								   size_t page_idx) {
	struct tmpfs_resource *tmp = (struct tmpfs_resource *)this;
	mutex_acquire(&this->lock);
	struct page *p = pc_get_page(this, page_idx, true);
	mutex_release(&this->lock);
	return p;
}

static void tmpfs_destroy(struct resource *this) {
	struct tmpfs_resource *tmp = (struct tmpfs_resource *)this;
	mutex_acquire(&this->lock);

	pa_destroy(this->pc.pages, true);

	if (tmp->symlink_target != NULL) {
		kfree(tmp->symlink_target, 'LMYS');
		tmp->symlink_target = NULL;
	}

	mutex_release(&this->lock);
}

static struct vfs_node *tmpfs_create(struct vfs_filesystem *fs,
									 struct vfs_node *parent, const char *name,
									 mode_t mode) {
	struct tmpfs_filesystem *tmpfs = (struct tmpfs_filesystem *)fs;

	struct tmpfs_resource *tmp_res =
		resource_create(sizeof(struct tmpfs_resource), 'RFMT');
	if (tmp_res == NULL) {
		return NULL;
	}

	if ((mode & S_IFMT) == 0) {
		mode |= S_IFREG;
	}

	if (S_ISREG(mode)) {
		tmp_res->res.pc.pages = pa_new();
		if (tmp_res->res.pc.pages == NULL) {
			kfree(tmp_res, 'RFMT');
			return NULL;
		}
		tmp_res->res.ops.read = tmpfs_read;
		tmp_res->res.ops.write = tmpfs_write;
		tmp_res->res.ops.get_page = tmpfs_get_page;
		tmp_res->res.ops.destroy = tmpfs_destroy;
		tmp_res->res.ops.readlink = tmpfs_readlink;
	}

	struct vfs_node *node = vfs_create_node(name, parent);
	if (node == NULL) {
		if (tmp_res->res.pc.pages != NULL) {
			pa_destroy(tmp_res->res.pc.pages, true);
		}
		kfree(tmp_res, 'RFMT');
		return NULL;
	}

	tmp_res->res.node = node;
	tmp_res->res.stat.st_dev = tmpfs->dev_id;
	tmp_res->res.stat.st_ino =
		__atomic_add_fetch(&tmpfs->next_ino, 1, __ATOMIC_SEQ_CST);
	tmp_res->res.stat.st_mode = (mode_t)mode;
	tmp_res->res.stat.st_nlink = 1;
	tmp_res->res.stat.st_blksize = PAGE_SIZE;

	uint64_t now = timer_get_ns() + time_at_boot * ONE_SECOND_IN_NS;
	timer_time_to_timespec(now, &tmp_res->res.stat.st_atim);
	timer_time_to_timespec(now, &tmp_res->res.stat.st_ctim);
	timer_time_to_timespec(now, &tmp_res->res.stat.st_mtim);

	node->res = &tmp_res->res;
	node->fs = fs;

	return node;
}

static struct vfs_node *tmpfs_symlink(struct vfs_filesystem *fs,
									  struct vfs_node *parent, const char *name,
									  const char *target) {
	struct tmpfs_filesystem *tmpfs = (struct tmpfs_filesystem *)fs;

	size_t target_len = strlen(target);
	char *target_copy = kmalloc(target_len + 1, 'LMYS');
	if (target_copy == NULL) {
		return NULL;
	}
	memcpy(target_copy, target, target_len + 1);

	struct tmpfs_resource *tmp_res =
		resource_create(sizeof(struct tmpfs_resource), 'RFMT');
	if (tmp_res == NULL) {
		kfree(target_copy, 'LMYS');
		return NULL;
	}

	tmp_res->symlink_target = target_copy;
	tmp_res->res.ops.readlink = tmpfs_readlink;
	tmp_res->res.ops.destroy = tmpfs_destroy;

	struct vfs_node *node = vfs_create_node(name, parent);
	if (node == NULL) {
		kfree(target_copy, 'LMYS');
		kfree(tmp_res, 'RFMT');
		return NULL;
	}

	tmp_res->res.node = node;
	tmp_res->res.stat.st_dev = tmpfs->dev_id;
	tmp_res->res.stat.st_ino =
		__atomic_add_fetch(&tmpfs->next_ino, 1, __ATOMIC_SEQ_CST);
	tmp_res->res.stat.st_mode = S_IFLNK | 0777;
	tmp_res->res.stat.st_size = target_len;
	tmp_res->res.stat.st_nlink = 1;
	tmp_res->res.stat.st_blksize = PAGE_SIZE;

	uint64_t now = timer_get_ns() + time_at_boot * ONE_SECOND_IN_NS;
	timer_time_to_timespec(now, &tmp_res->res.stat.st_atim);
	timer_time_to_timespec(now, &tmp_res->res.stat.st_ctim);
	timer_time_to_timespec(now, &tmp_res->res.stat.st_mtim);

	node->res = &tmp_res->res;
	node->fs = fs;
	return node;
}

static int tmpfs_mount(struct vfs_node *parent, const char *name,
					   struct vfs_node **out) {
	struct tmpfs_filesystem *tmpfs =
		kmalloc(sizeof(struct tmpfs_filesystem), 'SFMT');
	if (tmpfs == NULL) {
		return -ENOMEM;
	}

	memzero(tmpfs, sizeof(struct tmpfs_filesystem));
	tmpfs->fs.create = tmpfs_create;
	tmpfs->fs.symlink = tmpfs_symlink;
	tmpfs->dev_id = resource_create_dev_id();
	tmpfs->next_ino = 1;

	struct vfs_node *root =
		tmpfs_create(&tmpfs->fs, parent, name, S_IFDIR | 0755);
	if (root == NULL) {
		kfree(tmpfs, 'SFMT');
		return -ENOMEM;
	}

	*out = root;
	return 0;
}

void tmpfs_init(void) {
	vfs_register_filesystem("tmpfs", tmpfs_mount);
}
