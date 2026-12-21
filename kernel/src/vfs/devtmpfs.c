#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <sched/timer.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <vfs/devtmpfs.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

struct devtmpfs_filesystem {
	struct vfs_filesystem fs;
	dev_t dev_id;
	ino_t next_ino;
};

struct devtmpfs_resource {
	struct resource res;
	char *symlink_target;
};

static struct devtmpfs_filesystem devtmpfs = {0};
static struct vfs_node *devtmpfs_root = NULL;

static ssize_t devtmpfs_readlink(struct resource *this, char *buf,
								 size_t size) {
	struct devtmpfs_resource *d = (struct devtmpfs_resource *)this;
	if (d->symlink_target == NULL) {
		return -EINVAL;
	}

	size_t len = strlen(d->symlink_target);
	size_t to_copy = len < size ? len : size;
	memcpy(buf, d->symlink_target, to_copy);
	return (ssize_t)to_copy;
}

static struct vfs_node *devtmpfs_create(struct vfs_filesystem *fs,
										struct vfs_node *parent,
										const char *name, mode_t mode) {
	if (!S_ISDIR(mode)) {
		return NULL;
	}

	struct resource *dir_res =
		resource_create(sizeof(struct devtmpfs_resource), 'RDVD');
	if (dir_res == NULL) {
		return NULL;
	}

	struct vfs_node *node = vfs_create_node(name, parent);
	if (node == NULL) {
		resource_unref(dir_res);
		return NULL;
	}

	dir_res->node = node;
	dir_res->stat.st_dev = devtmpfs.dev_id;
	dir_res->stat.st_ino =
		__atomic_add_fetch(&devtmpfs.next_ino, 1, __ATOMIC_SEQ_CST);
	dir_res->stat.st_mode = mode;
	dir_res->stat.st_nlink = 1;
	dir_res->stat.st_blksize = PAGE_SIZE;

	node->res = dir_res;
	node->fs = fs;

	return node;
}

static struct vfs_node *devtmpfs_symlink(struct vfs_filesystem *fs,
										 struct vfs_node *parent,
										 const char *name, const char *target) {
	struct devtmpfs_filesystem *devtmpfs = (struct devtmpfs_filesystem *)fs;

	size_t target_len = strlen(target);
	char *target_copy = kmalloc(target_len + 1, 'LMYS');
	if (target_copy == NULL) {
		return NULL;
	}
	memcpy(target_copy, target, target_len + 1);

	struct devtmpfs_resource *devtmpfs_res =
		resource_create(sizeof(struct devtmpfs_resource), 'RDVD');
	if (devtmpfs_res == NULL) {
		kfree(target_copy, 'LMYS');
		return NULL;
	}

	devtmpfs_res->symlink_target = target_copy;
	devtmpfs_res->res.ops.readlink = devtmpfs_readlink;

	struct vfs_node *node = vfs_create_node(name, parent);
	if (node == NULL) {
		kfree(target_copy, 'LMYS');
		resource_unref((struct resource *)devtmpfs_res);
		return NULL;
	}

	devtmpfs_res->res.node = node;
	devtmpfs_res->res.stat.st_dev = devtmpfs->dev_id;
	devtmpfs_res->res.stat.st_ino =
		__atomic_add_fetch(&devtmpfs->next_ino, 1, __ATOMIC_SEQ_CST);
	devtmpfs_res->res.stat.st_mode = S_IFLNK | 0777;
	devtmpfs_res->res.stat.st_size = (off_t)target_len;
	devtmpfs_res->res.stat.st_nlink = 1;
	devtmpfs_res->res.stat.st_blksize = PAGE_SIZE;

	uint64_t now = timer_get_ns() + time_at_boot * ONE_SECOND_IN_NS;
	timer_time_to_timespec(now, &devtmpfs_res->res.stat.st_atim);
	timer_time_to_timespec(now, &devtmpfs_res->res.stat.st_ctim);
	timer_time_to_timespec(now, &devtmpfs_res->res.stat.st_mtim);

	node->res = &devtmpfs_res->res;
	node->fs = fs;
	return node;
}

static int devtmpfs_mount(struct vfs_node *source, const char *name,
						  struct vfs_node **out) {
	(void)source;
	(void)name;

	if (devtmpfs_root == NULL) {
		return -ENODEV;
	}

	*out = devtmpfs_root;
	return 0;
}

int devtmpfs_add_device(struct resource *res, const char *name,
						struct vfs_node *parent_node) {
	if (devtmpfs_root == NULL || res == NULL || name == NULL) {
		return -EINVAL;
	}

	if (parent_node == NULL) {
		parent_node = devtmpfs_root;
	}

	struct vfs_node *existing = NULL;
	if (vfs_path_to_node(devtmpfs_root, parent_node, name, 0, 0, &existing) ==
		0) {
		return -EEXIST;
	}

	struct vfs_node *node = vfs_create_node(name, parent_node);
	if (node == NULL) {
		return -ENOMEM;
	}

	resource_ref(res);
	res->node = node;
	res->stat.st_dev = devtmpfs.dev_id;
	res->stat.st_ino =
		__atomic_add_fetch(&devtmpfs.next_ino, 1, __ATOMIC_SEQ_CST);
	if ((res->stat.st_mode & S_IFMT) == 0) {
		res->stat.st_mode |= S_IFCHR | 0666;
	}
	res->stat.st_nlink = 1;

	uint64_t now = timer_get_ns() + time_at_boot * ONE_SECOND_IN_NS;
	timer_time_to_timespec(now, &res->stat.st_atim);
	timer_time_to_timespec(now, &res->stat.st_ctim);
	timer_time_to_timespec(now, &res->stat.st_mtim);

	node->res = res;
	node->fs = &devtmpfs.fs;

	return 0;
}

int devtmpfs_remove_device(const char *name, struct vfs_node *parent_node) {
	if (devtmpfs_root == NULL || name == NULL) {
		return -EINVAL;
	}

	if (parent_node == NULL) {
		parent_node = devtmpfs_root;
	}

	struct vfs_node *node = NULL;
	int ret = vfs_path_to_node(devtmpfs_root, parent_node, name, 0, 0, &node);
	if (ret < 0) {
		return ret;
	}

	if (node == devtmpfs_root) {
		return -EBUSY;
	}

	if (node->res != NULL) {
		resource_unref(node->res);
		node->res = NULL;
	}

	vfs_destroy_node(node);
	return 0;
}

void devtmpfs_init(void) {
	devtmpfs.fs.create = devtmpfs_create;
	devtmpfs.fs.symlink = devtmpfs_symlink;
	devtmpfs.dev_id = resource_create_dev_id();
	devtmpfs.next_ino = 1;

	devtmpfs_root = devtmpfs_create(&devtmpfs.fs, NULL, "dev", S_IFDIR | 0755);
	if (devtmpfs_root == NULL) {
		return;
	}

	vfs_register_filesystem("devtmpfs", devtmpfs_mount);
}

struct vfs_node *devtmpfs_create_dir(char *name) {
	return devtmpfs_create(&devtmpfs.fs, devtmpfs_root, name, S_IFDIR | 0755);
}
