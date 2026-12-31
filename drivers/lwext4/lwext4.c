#include <debug/debug.h>
#include <errno.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/virt.h>
#include <sched/timer.h>
#include <sys/stat.h>
#include <vfs/pc.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

#include "include/ext4.h"
#include "include/ext4_errno.h"
#include "include/ext4_fs.h"
#include "include/ext4_inode.h"

struct lwext4_filesystem {
	struct vfs_filesystem fs;

	struct resource *backing_device;
	dev_t dev_id;
	char *mount_point;

	struct ext4_blockdev_iface iface;
	struct ext4_blockdev bdev;
};

struct lwext4_resource {
	struct resource res;
	struct lwext4_filesystem *fs;
	ext4_file f_ptr;
	bool f_ptr_opened;
	char *path;
};

void *ext4_user_malloc(size_t size) {
	return kmalloc(size, 'TXEL');
}

void *ext4_user_calloc(size_t n, size_t size) {
	void *p = kmalloc(n * size, 'TXEL');
	if (p)
		memzero(p, n * size);
	return p;
}

void *ext4_user_realloc(void *ptr, size_t size) {
	return krealloc(ptr, size);
}

void ext4_user_free(void *ptr) {
	kfree(ptr, 'TXEL');
}

static int ext4_bdev_open(struct ext4_blockdev *bdev) {
	(void)bdev;
	return EOK;
}

static int ext4_bdev_read(struct ext4_blockdev *bdev, void *buf,
						  uint64_t blk_id, uint32_t blk_cnt) {
	struct resource *res = bdev->bdif->p_user;
	size_t bsize = bdev->bdif->ph_bsize;
	ssize_t r = res->ops.read(res, NULL, buf, blk_cnt * bsize, blk_id * bsize);
	return (r < 0) ? EIO : EOK;
}

static int ext4_bdev_write(struct ext4_blockdev *bdev, const void *buf,
						   uint64_t blk_id, uint32_t blk_cnt) {
	struct resource *res = bdev->bdif->p_user;
	size_t bsize = bdev->bdif->ph_bsize;
	ssize_t r = res->ops.write(res, NULL, buf, blk_cnt * bsize, blk_id * bsize);
	return (r < 0) ? EIO : EOK;
}

static int ext4_bdev_close(struct ext4_blockdev *bdev) {
	(void)bdev;
	return EOK;
}

static int ext4_bdev_lock(struct ext4_blockdev *bdev) {
	struct resource *res = bdev->bdif->p_user;
	// mutex_acquire(&res->lock);
	return EOK;
}

static int ext4_bdev_unlock(struct ext4_blockdev *bdev) {
	struct resource *res = bdev->bdif->p_user;
	// mutex_release(&res->lock);
	return EOK;
}

static char *join_path_and_name(const char *parent_path, const char *name) {
	size_t parent_path_len = strlen(parent_path);
	size_t name_len = strlen(name);
	size_t new_len = parent_path_len + name_len +
					 (parent_path[parent_path_len - 1] != '/') + 1;

	char *path = kmalloc(new_len, 'HTPE');
	if (path == NULL) {
		return NULL;
	}

	size_t cursor = 0;
	memcpy(&path[cursor], parent_path, parent_path_len);
	cursor += parent_path_len;
	if (parent_path[parent_path_len - 1] != '/') {
		path[cursor++] = '/';
	}
	memcpy(&path[cursor], name, name_len);
	cursor += name_len;
	path[cursor++] = '\0';

	return path;
}

static ssize_t lwext4_read(struct resource *this,
						   struct resource_handle *handle, void *buffer,
						   size_t length, off_t offset) {
	(void)handle;

	if (offset >= this->stat.st_size) {
		return 0;
	}

	size_t available = this->stat.st_size - offset;
	size_t to_read = length < available ? length : available;
	size_t remaining = to_read;
	size_t cur_off = (size_t)offset;
	uint8_t *dst = buffer;

	while (remaining > 0) {
		size_t page_idx = cur_off >> PAGE_SHIFT;
		size_t page_off = cur_off & (PAGE_SIZE - 1);
		size_t chunk = PAGE_SIZE - page_off;
		if (chunk > remaining) {
			chunk = remaining;
		}

		struct page *p = pc_get_page(this, page_idx, true);
		if (p == NULL) {
			break;
		} else {
			uint8_t *src =
				virt_phys_to_virt(p->page_frame_number << PAGE_SHIFT);
			memcpy(dst, src + page_off, chunk);
		}

		dst += chunk;
		cur_off += chunk;
		remaining -= chunk;
	}

	return (ssize_t)to_read;
}

// TODO: Take O_DIRECT into consideration and write directly rather
// than to the page cache in that case
static ssize_t lwext4_write(struct resource *this,
							struct resource_handle *handle, const void *buffer,
							size_t length, off_t offset) {
	(void)handle;

	size_t remaining = length;
	size_t cur_off = (size_t)offset;
	const uint8_t *src = buffer;
	size_t written = 0;

	while (remaining > 0) {
		size_t page_idx = cur_off >> PAGE_SHIFT;
		size_t page_off = cur_off % PAGE_SIZE;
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
		pc_mark_page_dirty(this, page_idx);

		src += chunk;
		cur_off += chunk;
		remaining -= chunk;
		written += chunk;
	}

	if (cur_off > this->stat.st_size) {
		this->stat.st_size = cur_off;
	}
	this->stat.st_blocks = this->stat.st_size / this->stat.st_blksize;

	return (ssize_t)written;
}

static ssize_t lwext4_readlink(struct resource *this, char *buf, size_t size) {
	struct lwext4_resource *ext = (struct lwext4_resource *)this;
	size_t bytes_read = 0;

	mutex_acquire(&this->lock);
	int r = ext4_readlink(ext->path, buf, size, &bytes_read);
	mutex_release(&this->lock);

	if (r != EOK) {
		return -r;
	}
	return (ssize_t)bytes_read;
}

static struct page *lwext4_get_page(struct resource *this, int flags,
									size_t page_idx) {
	(void)flags;

	return pc_get_page(this, page_idx, true);
}

static int lwext4_read_page(struct resource *this, struct page *page,
							size_t page_idx) {
	uint8_t *dst = virt_phys_to_virt(page->page_frame_number << PAGE_SHIFT);
	struct lwext4_resource *ext = (struct lwext4_resource *)this;

	mutex_acquire(&this->lock);

	int r = 0;

	if (!ext->f_ptr_opened) {
		r = ext4_fopen(&ext->f_ptr, ext->path, "r+");
		if (r != EOK) {
			mutex_release(&this->lock);
			return -r;
		}
		ext->f_ptr_opened = true;
	}

	if ((page_idx << PAGE_SHIFT) >= ext4_fsize(&ext->f_ptr)) {
		memzero(dst, PAGE_SIZE);
		mutex_release(&this->lock);
		return 0;
	}

	r = ext4_fseek(&ext->f_ptr, page_idx << PAGE_SHIFT, SEEK_SET);
	if (r != EOK) {
		mutex_release(&this->lock);
		return -r;
	}

	size_t bytes_read = 0;
	r = ext4_fread(&ext->f_ptr, dst, PAGE_SIZE, &bytes_read);

	if (bytes_read < PAGE_SIZE) {
		memzero(&dst[bytes_read], PAGE_SIZE - bytes_read);
	}

	mutex_release(&this->lock);
	return r != EOK ? -r : 0;
}

static int lwext4_write_page(struct resource *this, struct page *page,
							 size_t page_idx) {
	struct lwext4_resource *ext = (struct lwext4_resource *)this;

	if ((page_idx << PAGE_SHIFT) >= this->stat.st_size) {
		return 0;
	}

	mutex_acquire(&this->lock);

	int r = 0;

	if (!ext->f_ptr_opened) {
		r = ext4_fopen(&ext->f_ptr, ext->path, "r+");
		if (r != EOK) {
			mutex_release(&this->lock);
			return -r;
		}
		ext->f_ptr_opened = true;
	}

	size_t current_size = ext4_fsize(&ext->f_ptr);
	size_t bytes_written = 0;

	// Yuck
	if ((page_idx << PAGE_SHIFT) > current_size) {
		r = ext4_fseek(&ext->f_ptr, current_size, SEEK_SET);
		if (r != EOK) {
			mutex_release(&this->lock);
			return -r;
		}

		uint8_t zeros[512] = {0};
		size_t length_to_write = (page_idx << PAGE_SHIFT) - current_size;

		while (length_to_write > 0) {
			size_t chunk = (length_to_write > sizeof(zeros)) ? sizeof(zeros)
															 : length_to_write;
			r = ext4_fwrite(&ext->f_ptr, zeros, chunk, &bytes_written);
			if (r != EOK) {
				break;
			}

			length_to_write -= bytes_written;
		}
	} else {
		r = ext4_fseek(&ext->f_ptr, page_idx << PAGE_SHIFT, SEEK_SET);
	}

	if (r != EOK) {
		mutex_release(&this->lock);
		return -r;
	}

	uint8_t *src = virt_phys_to_virt(page->page_frame_number << PAGE_SHIFT);

	r = ext4_fwrite(
		&ext->f_ptr, src,
		MIN(PAGE_SIZE, this->stat.st_size - (page_idx << PAGE_SHIFT)),
		&bytes_written);

	mutex_release(&this->lock);

	return r != EOK ? -r : 0;
}

static void lwext4_destroy(struct resource *this) {
	struct lwext4_resource *ext = (struct lwext4_resource *)this;
	mutex_acquire(&this->lock);

	if (this->pc.pages != NULL) {
		pa_destroy(this->pc.pages, true);
	}

	if (ext->f_ptr_opened) {
		if (S_ISREG(this->stat.st_mode)) {
			ext4_fclose(&ext->f_ptr);
		}
	}

	if (S_ISDIR(this->stat.st_mode)) {
		ext4_dir_rm(ext->path);
	} else {
		ext4_fremove(ext->path);
	}

	if (ext->path != NULL) {
		kfree(ext->path, 'HTPE');
		ext->path = NULL;
	}

	mutex_release(&this->lock);
}

static struct vfs_node *lwext4_create_node(struct lwext4_filesystem *lwext4fs,
										   struct vfs_node *parent,
										   const char *name, char *full_path,
										   mode_t mode, uint64_t ino,
										   uint64_t size) {
	struct lwext4_resource *ext_res =
		resource_create(sizeof(struct lwext4_resource), 'REXE');
	if (ext_res == NULL) {
		return NULL;
	}

	ext_res->fs = lwext4fs;
	ext_res->path = full_path;

	if (S_ISREG(mode)) {
		ext_res->res.pc.pages = pa_new();
		if (ext_res->res.pc.pages == NULL) {
			ext_res->path = NULL;
			resource_unref((struct resource *)ext_res);
			return NULL;
		}
		ext_res->res.ops.read = lwext4_read;
		ext_res->res.ops.write = lwext4_write;
		ext_res->res.ops.get_page = lwext4_get_page;
		ext_res->res.ops.read_page = lwext4_read_page;
		ext_res->res.ops.write_page = lwext4_write_page;
	} else if (S_ISLNK(mode)) {
		ext_res->res.ops.readlink = lwext4_readlink;
	}

	struct vfs_node *node = vfs_create_node_(name, parent);
	if (node == NULL) {
		ext_res->path = NULL;
		resource_unref((struct resource *)ext_res);
		return NULL;
	}

	ext_res->res.ops.destroy = lwext4_destroy;

	ext_res->res.node = node;
	ext_res->res.stat.st_dev = lwext4fs->dev_id;
	ext_res->res.stat.st_ino = ino;
	ext_res->res.stat.st_mode = mode;
	ext_res->res.stat.st_size = size;
	ext_res->res.stat.st_nlink = 1;
	ext_res->res.stat.st_blksize = lwext4fs->iface.ph_bsize;

	uint64_t now = timer_get_ns() + (time_at_boot * ONE_SECOND_IN_NS);
	timer_time_to_timespec(now, &ext_res->res.stat.st_atim);
	timer_time_to_timespec(now, &ext_res->res.stat.st_ctim);
	timer_time_to_timespec(now, &ext_res->res.stat.st_mtim);

	node->res = (struct resource *)ext_res;
	node->fs = (struct vfs_filesystem *)lwext4fs;
	return node;
}

static struct vfs_node *lwext4_create(struct vfs_filesystem *fs,
									  struct vfs_node *parent, const char *name,
									  mode_t mode) {
	struct lwext4_filesystem *lwext4fs = (struct lwext4_filesystem *)fs;
	struct lwext4_resource *parent_res = (struct lwext4_resource *)parent->res;

	if ((mode & S_IFMT) == 0) {
		mode |= S_IFREG;
	}

	char *full_path = join_path_and_name(parent_res->path, name);
	if (full_path == NULL) {
		return NULL;
	}

	int r;
	if (S_ISDIR(mode)) {
		r = ext4_dir_mk(full_path);
	} else {
		ext4_file f;
		r = ext4_fopen(&f, full_path, "wb");
		if (r == EOK) {
			ext4_fclose(&f);
		}
	}

	if (r != EOK) {
		kfree(full_path, 'HTPE');
		return NULL;
	}

	ext4_mode_set(full_path, S_ISDIR(mode) ? mode & 01777 : mode & 07777);

	uint32_t ino = 0;
	struct ext4_inode inode = {0};
	ext4_raw_inode_fill(full_path, &ino, &inode);

	struct vfs_node *node =
		lwext4_create_node(lwext4fs, parent, name, full_path, mode, ino, 0);
	if (node == NULL) {
		kfree(full_path, 'HTPE');
	}
	return node;
}

static struct vfs_node *lwext4_symlink(struct vfs_filesystem *fs,
									   struct vfs_node *parent,
									   const char *name, const char *target) {
	struct lwext4_filesystem *lwext4fs = (struct lwext4_filesystem *)fs;
	struct lwext4_resource *parent_res = (struct lwext4_resource *)parent->res;

	char *full_path = join_path_and_name(parent_res->path, name);
	if (full_path == NULL) {
		return NULL;
	}

	int r = ext4_fsymlink(target, full_path);
	if (r != EOK) {
		kfree(full_path, 'HTPE');
		return NULL;
	}

	uint32_t ino = 0;
	struct ext4_inode inode = {0};
	ext4_raw_inode_fill(full_path, &ino, &inode);

	struct vfs_node *node = lwext4_create_node(
		lwext4fs, parent, name, full_path, S_IFLNK | 0777, ino, strlen(target));
	if (node == NULL) {
		kfree(full_path, 'HTPE');
	}
	return node;
}

static void lwext4_populate_dir(struct lwext4_filesystem *lwext4fs,
								struct vfs_node *dir_node,
								const char *dir_path) {
	ext4_dir d = {0};

	if (ext4_dir_open(&d, dir_path) != EOK) {
		return;
	}

	ext4_direntry *de = NULL;
	struct ext4_fs *efs = lwext4fs->bdev.fs;

	while ((de = ext4_dir_entry_next(&d)) != NULL) {
		const char *ename = (const char *)de->name;
		if (strcmp(ename, ".") == 0 || strcmp(ename, "..") == 0) {
			continue;
		}

		char *child_path = join_path_and_name(dir_path, ename);
		if (child_path == NULL) {
			continue;
		}

		struct ext4_inode_ref iref = {0};
		if (ext4_fs_get_inode_ref(efs, de->inode, &iref) != EOK) {
			kfree(child_path, 'HTPE');
			continue;
		}

		uint32_t raw_mode = ext4_inode_get_mode(&efs->sb, iref.inode);
		uint64_t size = ext4_inode_get_size(&efs->sb, iref.inode);
		ext4_fs_put_inode_ref(&iref);

		uint32_t mode = 0;
		if (de->inode_type == EXT4_DE_DIR || S_ISDIR(raw_mode)) {
			mode = S_IFDIR | (raw_mode & 01777);
			size = 0;
		} else if (de->inode_type == EXT4_DE_SYMLINK || S_ISLNK(raw_mode)) {
			mode = S_IFLNK | (raw_mode & 07777);
		} else {
			mode = S_IFREG | (raw_mode & 07777);
		}

		struct vfs_node *child = lwext4_create_node(
			lwext4fs, dir_node, ename, child_path, mode, de->inode, size);
		if (child == NULL) {
			kfree(child_path, 'HTPE');
			continue;
		}
	}

	ext4_dir_close(&d);
}

static void lwext4_populate(struct vfs_filesystem *fs,
							struct vfs_node *dir_node) {
	struct lwext4_filesystem *lwext4fs = (struct lwext4_filesystem *)fs;

	if (!S_ISDIR(dir_node->res->stat.st_mode)) {
		return;
	}

	if (dir_node->populated) {
		return;
	}

	struct lwext4_resource *dir_res = (struct lwext4_resource *)dir_node->res;
	lwext4_populate_dir(lwext4fs, dir_node, dir_res->path);
}

static int lwext4_mount(struct vfs_node *parent, const char *name,
						struct vfs_node **out) {
	if (parent == NULL || parent->res == NULL) {
		return -EBUSY;
	}

	struct lwext4_filesystem *lwext4fs =
		kmalloc(sizeof(struct lwext4_filesystem), 'XEWL');
	if (lwext4fs == NULL) {
		return -ENOMEM;
	}
	memzero(lwext4fs, sizeof(struct lwext4_filesystem));

	lwext4fs->backing_device = parent->res;
	lwext4fs->fs.create = lwext4_create;
	lwext4fs->fs.symlink = lwext4_symlink;
	lwext4fs->fs.populate = lwext4_populate;
	lwext4fs->dev_id = resource_create_dev_id();

	size_t name_len = strlen(name);

	lwext4fs->mount_point = kmalloc(
		name_len + (name[0] != '/') + (name[name_len - 1] != '/') + 1, 'HTPE');

	if (lwext4fs->mount_point == NULL) {
		kfree(lwext4fs, 'XEWL');
		return -ENOMEM;
	}

	size_t cursor = 0;
	if (name[0] != '/') {
		lwext4fs->mount_point[cursor++] = '/';
	}

	memcpy(&lwext4fs->mount_point[cursor], name, name_len);
	cursor += name_len;

	if (name[name_len - 1] != '/') {
		lwext4fs->mount_point[cursor++] = '/';
	}

	lwext4fs->mount_point[cursor++] = '\0';

	lwext4fs->iface.open = ext4_bdev_open;
	lwext4fs->iface.bread = ext4_bdev_read;
	lwext4fs->iface.bwrite = ext4_bdev_write;
	lwext4fs->iface.close = ext4_bdev_close;
	lwext4fs->iface.lock = ext4_bdev_lock;
	lwext4fs->iface.unlock = ext4_bdev_unlock;
	lwext4fs->iface.ph_bsize = parent->res->stat.st_blksize;
	lwext4fs->iface.ph_bcnt = parent->res->stat.st_blocks;
	lwext4fs->iface.ph_bbuf = kmalloc(parent->res->stat.st_blksize, 'FBLB');
	if (lwext4fs->iface.ph_bbuf == NULL) {
		kfree(lwext4fs->mount_point, 'HTPE');
		kfree(lwext4fs, 'XEWL');
		return -ENOMEM;
	}

	lwext4fs->iface.p_user = parent->res;
	lwext4fs->bdev.bdif = &lwext4fs->iface;
	lwext4fs->bdev.part_offset = 0;
	lwext4fs->bdev.part_size = parent->res->stat.st_size;

	int ret = ext4_device_register(&lwext4fs->bdev, parent->name);
	if (ret != EOK) {
		kfree(lwext4fs->iface.ph_bbuf, 'FBLB');
		kfree(lwext4fs->mount_point, 'HTPE');
		kfree(lwext4fs, 'XEWL');
		return -ret;
	}

	ret = ext4_mount(parent->name, lwext4fs->mount_point, false);
	if (ret != EOK) {
		ext4_device_unregister(parent->name);
		kfree(lwext4fs->iface.ph_bbuf, 'FBLB');
		kfree(lwext4fs->mount_point, 'HTPE');
		kfree(lwext4fs, 'XEWL');
		return -ret;
	}

	size_t mplen = strlen(lwext4fs->mount_point);
	char *root_path = kmalloc(mplen + 1, 'HTPE');
	if (root_path == NULL) {
		ext4_umount(lwext4fs->mount_point);
		ext4_device_unregister(parent->name);
		kfree(lwext4fs->iface.ph_bbuf, 'FBLB');
		kfree(lwext4fs->mount_point, 'HTPE');
		kfree(lwext4fs, 'XEWL');
		return -ENOMEM;
	}
	memcpy(root_path, lwext4fs->mount_point, mplen + 1);

	struct vfs_node *root = lwext4_create_node(lwext4fs, parent, name,
											   root_path, S_IFDIR | 0755, 2, 0);
	if (root == NULL) {
		kfree(root_path, 'HTPE');
		ext4_umount(lwext4fs->mount_point);
		ext4_device_unregister(parent->name);
		kfree(lwext4fs->iface.ph_bbuf, 'FBLB');
		kfree(lwext4fs->mount_point, 'HTPE');
		kfree(lwext4fs, 'XEWL');
		return -ENOMEM;
	}

	lwext4_populate_dir(lwext4fs, root, lwext4fs->mount_point);

	root->populated = true;

	*out = root;
	return 0;
}

void driver_entry(struct loaded_module *module) {
	(void)module;
	vfs_register_filesystem("ext2", lwext4_mount);
}
