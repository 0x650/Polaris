#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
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

static struct devtmpfs_filesystem devtmpfs = {0};
static struct vfs_node *devtmpfs_root = NULL;

static struct vfs_node *devtmpfs_create(struct vfs_filesystem *fs,
										struct vfs_node *parent,
										const char *name, mode_t mode) {
	if (!S_ISDIR(mode)) {
		return NULL;
	}

	struct resource *dir_res = resource_create(sizeof(struct resource), 'RDVD');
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

int devtmpfs_add_device(struct resource *res, const char *name) {
	if (devtmpfs_root == NULL || res == NULL || name == NULL) {
		return -EINVAL;
	}

	struct vfs_node *existing = NULL;
	if (vfs_path_to_node(devtmpfs_root, devtmpfs_root, name, 0, 0, &existing) ==
		0) {
		return -EEXIST;
	}

	struct vfs_node *node = vfs_create_node(name, devtmpfs_root);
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

	node->res = res;
	node->fs = &devtmpfs.fs;

	return 0;
}

int devtmpfs_remove_device(const char *name) {
	if (devtmpfs_root == NULL || name == NULL) {
		return -EINVAL;
	}

	struct vfs_node *node = NULL;
	int ret = vfs_path_to_node(devtmpfs_root, devtmpfs_root, name, 0, 0, &node);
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
	devtmpfs.dev_id = resource_create_dev_id();
	devtmpfs.next_ino = 1;

	devtmpfs_root = devtmpfs_create(&devtmpfs.fs, NULL, "dev", S_IFDIR | 0755);
	if (devtmpfs_root == NULL) {
		return;
	}

	vfs_register_filesystem("devtmpfs", devtmpfs_mount);
}
