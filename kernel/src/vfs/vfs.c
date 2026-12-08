#include <debug/debug.h>
#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <stddef.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

struct vfs_node *vfs_root = NULL;

static struct vfs_node *vfs_resolve_mount(struct vfs_node *node) {
	while (node != NULL && node->mount != NULL) {
		node = node->mount;
	}
	return node;
}

static struct vfs_node *vfs_create_node_(const char *name,
										 struct vfs_node *parent) {
	struct vfs_node *node = kmalloc(sizeof(struct vfs_node), ' SFV');
	if (node == NULL) {
		return NULL;
	}

	memset(node, 0, sizeof(struct vfs_node));

	node->name = kmalloc(strlen(name) + 1, 'NVSF');
	if (node->name == NULL) {
		kfree(node, ' SFV');
		return NULL;
	}
	strcpy(node->name, name);

	if (parent != NULL) {
		node->parent = parent;
		parent->child_nodes_count++;
		llist_push_back(&parent->child_nodes, &node->links);
	}

	return node;
}

struct vfs_node *vfs_create_node(const char *name, struct vfs_node *parent) {
	if (parent != NULL) {
		mutex_acquire(&parent->lock);
	}
	struct vfs_node *node = vfs_create_node_(name, parent);
	if (parent != NULL) {
		mutex_release(&parent->lock);
	}
	return node;
}

void vfs_destroy_node(struct vfs_node *node) {
	if (node->name != NULL) {
		kfree(node->name, 'NVSF');
	}
	if (node->parent) {
		mutex_acquire(&node->parent->lock);
		node->parent->child_nodes_count--;
		llist_node_delete(&node->parent->child_nodes, &node->links);
		mutex_release(&node->parent->lock);
	}
	resource_unref(node->res);
	kfree(node, ' SFV');
}

static void vfs_recursive_dump_node(struct vfs_node *node, size_t tab_count) {
	char tabs[256] = {0};

	if (tab_count > sizeof(tabs) - 1) {
		tab_count = sizeof(tabs) - 1;
	}

	memset(tabs, '\t', tab_count);
	kprintf("%s%s\r\n", tabs, node->name);

	mutex_acquire(&node->lock);
	if (node->child_nodes_count == 0) {
		mutex_release(&node->lock);
		return;
	}

	LLIST_FOR_EACH_SAFE(node->child_nodes, current, next) {
		struct vfs_node *child = CONTAINER_OF(current, struct vfs_node, links);
		vfs_recursive_dump_node(vfs_resolve_mount(child), tab_count + 1);
	}

	mutex_release(&node->lock);
}

void vfs_dump_node(struct vfs_node *node) {
	if (node == NULL) {
		node = vfs_root;
	}
	vfs_recursive_dump_node(vfs_resolve_mount(node), 0);
}

int vfs_path_to_node(struct vfs_node *root_node, struct vfs_node *cwd_node,
					 const char *path, int flags, mode_t mode,
					 struct vfs_node **node) {
	if (node == NULL || path == NULL) {
		return -EFAULT;
	}

	if (root_node == NULL) {
		root_node = vfs_root;
	}

	if (cwd_node == NULL) {
		cwd_node = root_node;
	}

	struct vfs_node *working_node = cwd_node;
	const char *working_path = path;

	if (path[0] == '/') {
		working_node = root_node;
		working_path++;
	}

	working_node = vfs_resolve_mount(working_node);

	while (*working_path != '\0') {
		char temp[256] = {0};
		size_t i = 0;
		for (i = 0; working_path[i] != '/' && working_path[i] != '\0'; i++) {
			if (i >= sizeof(temp) - 1) {
				return -ENAMETOOLONG;
			}
			temp[i] = working_path[i];
		}

		if (working_path[i] == '/') {
			i++;
		}

		const char *next_path = working_path + i;
		bool is_last = (*next_path == '\0');
		working_path = next_path;

		if (temp[0] == '\0' || strcmp(temp, ".") == 0) {
			continue;
		}

		if (strcmp(temp, "..") == 0) {
			if (working_node->parent != NULL) {
				working_node = vfs_resolve_mount(working_node->parent);
			}
			continue;
		}

		if (working_node->res != NULL &&
			!S_ISDIR(working_node->res->stat.st_mode)) {
			return -ENOTDIR;
		}

		struct vfs_node *found_node = NULL;

		mutex_acquire(&working_node->lock);
		LLIST_FOR_EACH_SAFE(working_node->child_nodes, current, next) {
			struct vfs_node *child =
				CONTAINER_OF(current, struct vfs_node, links);
			if (strcmp(child->name, temp) == 0) {
				found_node = child;
				break;
			}
		}
		mutex_release(&working_node->lock);

		if (found_node != NULL) {
			if (is_last && (flags & O_CREAT) && (flags & O_EXCL)) {
				return -EEXIST;
			}
			working_node = vfs_resolve_mount(found_node);
			continue;
		}

		if (is_last && (flags & O_CREAT)) {
			if (working_node->fs == NULL || working_node->fs->create == NULL) {
				return -EROFS;
			}

			found_node = working_node->fs->create(working_node->fs,
												  working_node, temp, mode);
			if (found_node == NULL) {
				return -ENOMEM;
			}

			working_node = found_node;
			continue;
		}

		return -ENOENT;
	}

	*node = working_node;
	return 0;
}

#define MAX_FILE_SYSTEMS 10
static struct filesystem filesystems[MAX_FILE_SYSTEMS] = {0};
static size_t filesystem_count = 0;

bool vfs_register_filesystem(const char *name, void *fs_mount) {
	if (filesystem_count >= MAX_FILE_SYSTEMS) {
		return false;
	}

	filesystems[filesystem_count].name = name;
	filesystems[filesystem_count++].mount = fs_mount;
	return true;
}

static struct filesystem *vfs_get_filesystem(const char *name) {
	for (size_t i = 0; i < filesystem_count; i++) {
		if (strcmp(name, filesystems[i].name) == 0) {
			return &filesystems[i];
		}
	}
	return NULL;
}

int vfs_mount(struct vfs_node *parent, const char *source, const char *target,
			  const char *filesystem_name) {

	int ret = 0;
	if (target == NULL || filesystem_name == NULL) {
		return -EINVAL;
	}

	struct filesystem *fs = vfs_get_filesystem(filesystem_name);
	if (fs == NULL || fs->mount == NULL) {
		return -ENODEV;
	}

	struct vfs_node *source_node = NULL;
	if (source != NULL && source[0] != '\0') {
		ret = vfs_path_to_node(vfs_root, parent ? parent : vfs_root, source, 0,
							   0, &source_node);
		if (ret < 0) {
			return ret;
		}
	}

	if (vfs_root == NULL) {
		if (strcmp(target, "/") != 0) {
			return -ENOENT;
		}

		struct vfs_node *mount_root = NULL;
		ret = fs->mount(source_node, "/", &mount_root);
		if (ret < 0) {
			return ret;
		}

		vfs_root = mount_root;

		kprintf("vfs: Mounted %s on \"%s\"\r\n", filesystem_name, target);

		return 0;
	}

	struct vfs_node *target_node = NULL;
	ret = vfs_path_to_node(vfs_root, parent ? parent : vfs_root, target, 0, 0,
						   &target_node);
	if (ret < 0) {
		return ret;
	}

	if (target_node->res != NULL && !S_ISDIR(target_node->res->stat.st_mode)) {
		return -ENOTDIR;
	}

	struct vfs_node *mount_root = NULL;
	ret = fs->mount(source_node, target_node->name, &mount_root);
	if (ret < 0) {
		return ret;
	}

	mutex_acquire(&target_node->lock);
	mount_root->parent = target_node->parent;
	target_node->mount = mount_root;
	mutex_release(&target_node->lock);

	if (source != NULL) {
		kprintf("vfs: Mounted \"%s\" on \"%s\" with file system %s\r\n", source,
				target, filesystem_name);
	} else {
		kprintf("vfs: Mounted %s on \"%s\"\r\n", filesystem_name, target);
	}

	return ret;
}

int vfs_open(struct vfs_node *root_node, struct vfs_node *cwd_node,
			 const char *path, int flags, mode_t mode,
			 struct resource_handle **out) {
	if (out == NULL || path == NULL) {
		return -EFAULT;
	}

	struct vfs_node *node = NULL;
	int err = vfs_path_to_node(root_node, cwd_node, path, flags, mode, &node);
	if (err < 0) {
		return err;
	}

	if (node->res == NULL) {
		return -ENOENT;
	}

	bool is_dir = S_ISDIR(node->res->stat.st_mode);
	if ((flags & O_DIRECTORY) && !is_dir) {
		return -ENOTDIR;
	}
	if (is_dir && ((flags & O_ACCMODE) != O_RDONLY)) {
		return -EISDIR;
	}

	struct resource_handle *handle =
		kmalloc(sizeof(struct resource_handle), 'HSRV');
	if (handle == NULL) {
		return -ENOMEM;
	}

	handle->res = node->res;
	handle->position = 0;
	handle->flags = flags & FILE_STATUS_FLAGS_MASK;
	resource_ref(handle->res);

	if (handle->res->ops.open != NULL) {
		err = handle->res->ops.open(node, handle);
		if (err < 0) {
			resource_unref(handle->res);
			kfree(handle, 'HSRV');
			return err;
		}
	}

	if ((flags & O_TRUNC) && S_ISREG(handle->res->stat.st_mode) &&
		((flags & O_ACCMODE) != O_RDONLY)) {
		if (handle->res->ops.truncate != NULL) {
			err = handle->res->ops.truncate(handle->res, 0);
			if (err < 0) {
				vfs_close(handle);
				return err;
			}
		}
	}

	*out = handle;
	return 0;
}

int vfs_close(struct resource_handle *handle) {
	if (handle == NULL) {
		return -EBADF;
	}

	int err = 0;
	if (handle->res != NULL) {
		if (handle->res->ops.close != NULL) {
			err = handle->res->ops.close(handle);
		}
		resource_unref(handle->res);
	}

	kfree(handle, 'HSRV');
	return err;
}

ssize_t vfs_read(struct resource_handle *handle, void *buffer, size_t length) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}
	if ((handle->flags & O_ACCMODE) == O_WRONLY) {
		return -EBADF;
	}

	ssize_t n =
		handle->res->ops.read(handle->res, buffer, length, handle->position);
	if (n > 0) {
		handle->position += n;
	}
	return n;
}

ssize_t vfs_write(struct resource_handle *handle, const void *buffer,
				  size_t length) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}
	if ((handle->flags & O_ACCMODE) == O_RDONLY) {
		return -EBADF;
	}

	if (handle->flags & O_APPEND) {
		handle->position = handle->res->stat.st_size;
	}

	ssize_t n =
		handle->res->ops.write(handle->res, buffer, length, handle->position);
	if (n > 0) {
		handle->position += n;
	}
	return n;
}

int vfs_seek(struct resource_handle *handle, off_t offset, int whence) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}

	off_t new_pos = handle->position;
	switch (whence) {
		case SEEK_SET:
			new_pos = offset;
			break;
		case SEEK_CUR:
			new_pos += offset;
			break;
		case SEEK_END:
			new_pos = handle->res->stat.st_size;
			new_pos += offset;
			break;
		default:
			return -EINVAL;
	}

	if (new_pos < 0) {
		return -EINVAL;
	}

	handle->position = new_pos;

	return 0;
}
