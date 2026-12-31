#include <debug/debug.h>
#include <errno.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <stddef.h>
#include <vfs/pc.h>
#include <vfs/resource.h>
#include <vfs/vfs.h>

struct vfs_node *vfs_root = NULL;

static struct vfs_node *vfs_resolve_mount(struct vfs_node *node) {
	while (node != NULL && node->mount != NULL) {
		node = node->mount;
	}
	return node;
}

struct vfs_node *vfs_create_node_(const char *name, struct vfs_node *parent) {
	struct vfs_node *node = kmalloc(sizeof(struct vfs_node), ' SFV');
	if (node == NULL) {
		return NULL;
	}

	memzero(node, sizeof(struct vfs_node));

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
	if (node->parent != NULL) {
		mutex_acquire(&node->parent->lock);
		node->parent->child_nodes_count--;
		llist_node_delete(&node->parent->child_nodes, &node->links);
		mutex_release(&node->parent->lock);
	}

	if (node->name != NULL) {
		kfree(node->name, 'NVSF');
	}

	if (node->res != NULL) {
		resource_unref(node->res);
	}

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

#define VFS_PATH_MAX 4096
#define SYMLINK_DEPTH 40

static int vfs_path_to_node_(struct vfs_node *root_node,
							 struct vfs_node *cwd_node, const char *path,
							 int flags, mode_t mode, struct vfs_node **node,
							 size_t symlink_depth) {
	if (node == NULL || path == NULL) {
		return -EFAULT;
	}
	if (path[0] == '\0') {
		return -ENOENT;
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
		while (*working_path == '/') {
			working_path++;
		}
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

		bool has_slash = (working_path[i] == '/');
		while (working_path[i] == '/') {
			i++;
		}

		const char *next_path = working_path + i;
		bool is_last = (*next_path == '\0');
		working_path = next_path;

		if (temp[0] == '\0' || strcmp(temp, ".") == 0) {
			continue;
		}

		if (strcmp(temp, "..") == 0) {
			if (working_node != root_node && working_node->parent != NULL) {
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

		// File system drivers will have to keep in mind the node populate
		// is called on is already locked
		if (!working_node->populated) {
			if (working_node->fs != NULL &&
				working_node->fs->populate != NULL) {
				working_node->fs->populate(working_node->fs, working_node);
			}
			working_node->populated = true;
		}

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
			if (is_last && !has_slash && (flags & O_CREAT) &&
				(flags & O_EXCL)) {
				return -EEXIST;
			}

			bool is_symlink = found_node->res != NULL &&
							  S_ISLNK(found_node->res->stat.st_mode);
			bool should_follow =
				is_symlink && (!is_last || has_slash || !(flags & O_NOFOLLOW));

			if (should_follow) {
				if (symlink_depth++ >= SYMLINK_DEPTH) {
					return -ELOOP;
				}

				if (found_node->res->ops.readlink == NULL) {
					return -EINVAL;
				}

				char *target_path = kmalloc(VFS_PATH_MAX, 'HTAP');
				if (target_path == NULL) {
					return -ENOMEM;
				}

				ssize_t target_len = found_node->res->ops.readlink(
					found_node->res, target_path, VFS_PATH_MAX - 1);
				if (target_len <= 0) {
					kfree(target_path, 'HTAP');
					return target_len < 0 ? (int)target_len : -ENOENT;
				}
				target_path[target_len] = '\0';

				struct vfs_node *resolved = NULL;
				int ret = vfs_path_to_node_(
					root_node, working_node, target_path, is_last ? flags : 0,
					is_last ? mode : 0, &resolved, symlink_depth);

				kfree(target_path, 'HTAP');

				if (ret < 0) {
					return ret;
				}

				working_node = vfs_resolve_mount(resolved);
				if (has_slash && working_node->res != NULL &&
					!S_ISDIR(working_node->res->stat.st_mode)) {
					return -ENOTDIR;
				}

				continue;
			}

			working_node = vfs_resolve_mount(found_node);

			if (has_slash && working_node->res != NULL &&
				!S_ISDIR(working_node->res->stat.st_mode)) {
				return -ENOTDIR;
			}
			continue;
		}

		if (is_last && (flags & O_CREAT)) {
			if (has_slash && !S_ISDIR(mode)) {
				return -EISDIR;
			}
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

int vfs_path_to_node(struct vfs_node *root_node, struct vfs_node *cwd_node,
					 const char *path, int flags, mode_t mode,
					 struct vfs_node **node) {
	return vfs_path_to_node_(root_node, cwd_node, path, flags, mode, node, 0);
}

static int vfs_node_to_absolute_path(struct vfs_node *node, char *path,
									 size_t length) {
	if (node == NULL || path == NULL || length == 0) {
		return -EINVAL;
	}

	if (node == vfs_root) {
		if (length < 2) {
			return -ERANGE;
		}
		path[0] = '/';
		path[1] = '\0';
		return 0;
	}

	size_t pos = length - 1;
	path[pos] = '\0';

	while (node != NULL && node != vfs_root) {
		size_t name_len = strlen(node->name);

		if (name_len + 1 > pos) {
			return -ERANGE;
		}

		pos -= name_len;
		memcpy(&path[pos], node->name, name_len);
		path[--pos] = '/';

		node = node->parent;
	}

	if (node != vfs_root) {
		return -ENOENT;
	}

	memmove(path, &path[pos], length - pos);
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

int vfs_switch_root(struct vfs_node *mount_point) {
	struct vfs_node *old_root = vfs_root;
	if (old_root == NULL || mount_point == NULL || mount_point == old_root) {
		return -EINVAL;
	}

	mutex_acquire(&mount_point->lock);
	struct vfs_node *new_root = vfs_resolve_mount(mount_point);
	if (new_root == NULL || new_root == old_root) {
		mutex_release(&mount_point->lock);
		return -EINVAL;
	}
	mount_point->mount = NULL;
	mutex_release(&mount_point->lock);

	if (old_root == new_root) {
		return -EINVAL;
	}

	mutex_acquire(&old_root->lock);
	mutex_acquire(&new_root->lock);

	LLIST_FOR_EACH_SAFE(old_root->child_nodes, current, next) {
		struct vfs_node *child = CONTAINER_OF(current, struct vfs_node, links);
		if (child == mount_point || child->mount == NULL) {
			continue;
		}

		struct vfs_node *existing = NULL;
		LLIST_FOR_EACH_SAFE(new_root->child_nodes, cur, nxt) {
			struct vfs_node *cand = CONTAINER_OF(cur, struct vfs_node, links);
			if (strcmp(cand->name, child->name) == 0) {
				existing = cand;
				break;
			}
		}

		if (existing != NULL && existing->res != NULL &&
			!S_ISDIR(existing->res->stat.st_mode)) {
			kprintf(
				"vfs: New root \"/%s\" is not a directory, skipping mount\r\n",
				child->name);
			continue;
		}

		struct vfs_node *mounted = child->mount;
		child->mount = NULL;

		if (existing != NULL) {
			struct vfs_node *top = existing;
			while (top->mount != NULL) {
				top = top->mount;
			}
			top->mount = mounted;
			for (struct vfs_node *m = mounted; m != NULL; m = m->mount) {
				m->parent = existing->parent;
			}
		} else {
			old_root->child_nodes_count--;
			llist_node_delete(&old_root->child_nodes, &child->links);

			child->parent = new_root;
			child->mount = mounted;
			for (struct vfs_node *m = mounted; m != NULL; m = m->mount) {
				m->parent = new_root;
			}
			new_root->child_nodes_count++;
			llist_push_back(&new_root->child_nodes, &child->links);
		}
	}

	new_root->parent = NULL;
	if (new_root->name != NULL) {
		kfree(new_root->name, 'NVSF');
	}
	new_root->name = "/";

	mutex_release(&new_root->lock);
	mutex_release(&old_root->lock);

	__atomic_store_n(&vfs_root, new_root, __ATOMIC_SEQ_CST);

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;
	if (running_proc->root_node == old_root) {
		running_proc->root_node = new_root;
	}
	if (running_proc->cwd_node == old_root) {
		running_proc->cwd_node = new_root;
	}

	return 0;
}

int vfs_open(struct vfs_node *root_node, struct vfs_node *cwd_node,
			 const char *path, int flags, mode_t mode,
			 struct resource_handle **out) {
	if (out == NULL || path == NULL) {
		return -EFAULT;
	}

	struct vfs_node *node = NULL;
	int ret = vfs_path_to_node(root_node, cwd_node, path, flags, mode, &node);
	if (ret < 0) {
		return ret;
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

	handle->node = node;
	handle->res = node->res;
	handle->position = 0;
	handle->flags = flags & FILE_STATUS_FLAGS_MASK;
	resource_ref(handle->res);

	if (handle->res->ops.open != NULL) {
		ret = handle->res->ops.open(node, handle);
		if (ret < 0) {
			resource_unref(handle->res);
			kfree(handle, 'HSRV');
			return ret;
		}
	}

	if ((flags & O_TRUNC) && S_ISREG(handle->res->stat.st_mode) &&
		((flags & O_ACCMODE) != O_RDONLY)) {
		if (handle->res->ops.truncate != NULL) {
			ret = handle->res->ops.truncate(handle->res, 0);
			if (ret < 0) {
				vfs_close(handle);
				return ret;
			}
		}
	}

	*out = handle;
	return 0;
}

static int vfs_resolve_parent(struct vfs_node *root_node,
							  struct vfs_node *cwd_node, const char *path,
							  struct vfs_node **parent_out, char **name_out) {
	if (path == NULL || parent_out == NULL || name_out == NULL) {
		return -EFAULT;
	}

	if (root_node == NULL) {
		root_node = vfs_root;
	}
	if (cwd_node == NULL) {
		cwd_node = root_node;
	}

	size_t len = strlen(path);
	if (len == 0) {
		return -ENOENT;
	}

	// Trailing slash is invalid for creating a symlink
	if (path[len - 1] == '/') {
		return -EEXIST;
	}

	const char *base_name = vfs_get_name_from_path(path);

	size_t base_len = (size_t)((path + len) - base_name);
	if (base_len == 0 || strcmp(base_name, ".") == 0 ||
		strcmp(base_name, "..") == 0) {
		return -EINVAL;
	}

	*name_out = (char *)base_name;

	struct vfs_node *parent = NULL;

	if (base_name == path) {
		parent = vfs_resolve_mount(cwd_node);
	} else {
		size_t dir_len = base_name - path;
		while (dir_len > 0 && path[dir_len - 1] == '/') {
			dir_len--;
		}

		if (dir_len == 0) {
			parent = vfs_resolve_mount(root_node);
		} else {
			char *dir_path = kmalloc(dir_len + 1, 'HTAP');
			if (dir_path == NULL) {
				return -ENOMEM;
			}
			memcpy(dir_path, path, dir_len);
			dir_path[dir_len] = '\0';

			int ret =
				vfs_path_to_node(root_node, cwd_node, dir_path, 0, 0, &parent);
			kfree(dir_path, 'HTAP');
			if (ret < 0) {
				return ret;
			}
		}
	}

	if (parent == NULL) {
		return -ENOENT;
	}
	if (parent->res != NULL && !S_ISDIR(parent->res->stat.st_mode)) {
		return -ENOTDIR;
	}

	*parent_out = parent;
	return 0;
}

int vfs_symlink(struct vfs_node *root_node, struct vfs_node *cwd_node,
				const char *target, const char *link_path) {
	if (target == NULL || link_path == NULL) {
		return -EFAULT;
	}
	if (target[0] == '\0') {
		return -ENOENT;
	}

	struct vfs_node *parent = NULL;
	char *name = NULL;
	int ret =
		vfs_resolve_parent(root_node, cwd_node, link_path, &parent, &name);
	if (ret < 0) {
		return ret;
	}

	if (parent->res == NULL || !S_ISDIR(parent->res->stat.st_mode)) {
		return -ENOTDIR;
	}
	if (parent->fs == NULL || parent->fs->symlink == NULL) {
		return -EROFS;
	}

	mutex_acquire(&parent->lock);
	LLIST_FOR_EACH_SAFE(parent->child_nodes, current, next) {
		struct vfs_node *child = CONTAINER_OF(current, struct vfs_node, links);
		if (strcmp(child->name, name) == 0) {
			mutex_release(&parent->lock);
			return -EEXIST;
		}
	}
	mutex_release(&parent->lock);

	struct vfs_node *link =
		parent->fs->symlink(parent->fs, parent, name, target);
	return link != NULL ? 0 : -ENOMEM;
}

ssize_t vfs_readlink(struct vfs_node *root_node, struct vfs_node *cwd_node,
					 const char *path, char *buf, size_t size) {
	if (path == NULL || buf == NULL) {
		return -EFAULT;
	}

	struct vfs_node *node = NULL;
	int ret = vfs_path_to_node(root_node, cwd_node, path, O_NOFOLLOW, 0, &node);
	if (ret < 0) {
		return ret;
	}

	if (node->res == NULL || !S_ISLNK(node->res->stat.st_mode) ||
		node->res->ops.readlink == NULL) {
		return -EINVAL;
	}

	return node->res->ops.readlink(node->res, buf, size);
}

int vfs_unlink(struct vfs_node *root_node, struct vfs_node *cwd_node,
			   const char *path, int flags) {
	struct vfs_node *found = NULL;
	int ret =
		vfs_path_to_node(root_node, cwd_node, path, O_NOFOLLOW, 0, &found);

	if (ret < 0) {
		return ret;
	}

	if (found->mount != NULL || found == vfs_root || found == root_node) {
		return -EBUSY;
	}

	bool is_dir = found->res != NULL && S_ISDIR(found->res->stat.st_mode);
	if ((flags & AT_REMOVEDIR) == 0 && is_dir) {
		return -EISDIR;
	}
	if ((flags & AT_REMOVEDIR) != 0 && !is_dir) {
		return -ENOTDIR;
	}

	if (is_dir) {
		mutex_acquire(&found->lock);
		if (!found->populated) {
			if (found->fs != NULL && found->fs->populate != NULL) {
				found->fs->populate(found->fs, found);
			}
			found->populated = true;
		}
		mutex_release(&found->lock);
	}

	mutex_acquire(&found->lock);
	if (found->child_nodes_count > 0) {
		mutex_release(&found->lock);
		return -ENOTEMPTY;
	}
	mutex_release(&found->lock);

	vfs_destroy_node(found);
	return 0;
}

int vfs_close(struct resource_handle *handle) {
	if (handle == NULL) {
		return -EBADF;
	}

	int ret = 0;
	if (handle->res != NULL) {
		if (handle->res->ops.close != NULL) {
			ret = handle->res->ops.close(handle);
		}
		resource_unref(handle->res);
	}

	kfree(handle, 'HSRV');
	return ret;
}

ssize_t vfs_read(struct resource_handle *handle, void *buffer, size_t length) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}
	if ((handle->flags & O_ACCMODE) == O_WRONLY) {
		return -EBADF;
	}

	ssize_t n = handle->res->ops.read(handle->res, handle, buffer, length,
									  handle->position);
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

	ssize_t n = handle->res->ops.write(handle->res, handle, buffer, length,
									   handle->position);
	if (n > 0) {
		handle->position += n;
	}
	return n;
}

ssize_t vfs_seek(struct resource_handle *handle, off_t offset, int whence) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}

	switch (handle->res->stat.st_mode & S_IFMT) {
		case S_IFCHR:
		case S_IFIFO:
		case S_IFSOCK:
			return -ESPIPE;
		default:
			break;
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

	return new_pos;
}

ssize_t vfs_ioctl(struct resource_handle *handle, uint64_t request,
				  uintptr_t arg) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}

	return handle->res->ops.ioctl(handle->res, handle, request, arg);
}

static unsigned char vfs_mode_to_dtype(mode_t mode) {
	switch (mode & S_IFMT) {
		case S_IFREG:
			return DT_REG;
		case S_IFDIR:
			return DT_DIR;
		case S_IFCHR:
			return DT_CHR;
		case S_IFBLK:
			return DT_BLK;
		case S_IFIFO:
			return DT_FIFO;
		case S_IFLNK:
			return DT_LNK;
		case S_IFSOCK:
			return DT_SOCK;
		default:
			return DT_UNKNOWN;
	}
}

static bool vfs_write_in_dirent_entry(uint8_t *buf, size_t size, size_t *offset,
									  ino_t ino, off_t next_pos,
									  unsigned char type, const char *name) {
	size_t name_len = strlen(name);
	size_t reclen =
		ALIGN_UP(__builtin_offsetof(struct dirent, d_name) + name_len + 1, 8);

	if (*offset + reclen > size) {
		return false;
	}

	struct dirent *ent = (struct dirent *)(buf + *offset);
	memzero(ent, reclen);
	ent->d_ino = ino;
	ent->d_off = next_pos;
	ent->d_reclen = (unsigned short)reclen;
	ent->d_type = type;
	memcpy(ent->d_name, name, name_len + 1);

	*offset += reclen;
	return true;
}

ssize_t vfs_readdir(struct resource_handle *handle, void *buffer,
					size_t length) {
	if (handle == NULL || handle->res == NULL) {
		return -EBADF;
	}
	if (handle->node == NULL || !S_ISDIR(handle->res->stat.st_mode)) {
		return -ENOTDIR;
	}

	struct vfs_node *dir = vfs_resolve_mount(handle->node);
	uint8_t *out = buffer;
	size_t bytes_written = 0;
	mutex_acquire(&dir->lock);

	if (!dir->populated) {
		if (dir->fs != NULL && dir->fs->populate != NULL) {
			dir->fs->populate(dir->fs, dir);
		}
		dir->populated = true;
	}

	if (handle->position == 0) {
		ino_t ino = dir->res != NULL ? dir->res->stat.st_ino : 0;
		if (!vfs_write_in_dirent_entry(out, length, &bytes_written, ino, 1,
									   DT_DIR, ".")) {
			mutex_release(&dir->lock);
			return -EINVAL;
		}
		handle->position = 1;
	}

	if (handle->position == 1) {
		struct vfs_node *parent =
			dir->parent != NULL ? vfs_resolve_mount(dir->parent) : dir;
		ino_t ino = parent->res != NULL ? parent->res->stat.st_ino : 0;
		if (!vfs_write_in_dirent_entry(out, length, &bytes_written, ino, 2,
									   DT_DIR, "..")) {
			mutex_release(&dir->lock);
			return bytes_written > 0 ? (ssize_t)bytes_written : -EINVAL;
		}
		handle->position = 2;
	}

	off_t idx = 2;
	LLIST_FOR_EACH_SAFE(dir->child_nodes, current, next) {
		struct vfs_node *child = CONTAINER_OF(current, struct vfs_node, links);

		if (idx < handle->position) {
			idx++;
			continue;
		}

		struct vfs_node *resolved = vfs_resolve_mount(child);
		ino_t ino = resolved->res != NULL ? resolved->res->stat.st_ino : 0;
		unsigned char dtype =
			resolved->res != NULL
				? vfs_mode_to_dtype(resolved->res->stat.st_mode)
				: DT_UNKNOWN;

		if (!vfs_write_in_dirent_entry(out, length, &bytes_written, ino,
									   idx + 1, dtype, child->name)) {
			if (bytes_written == 0) {
				mutex_release(&dir->lock);
				return -EINVAL;
			}
			break;
		}

		idx++;
		handle->position = idx;
	}

	mutex_release(&dir->lock);
	return (ssize_t)bytes_written;
}

struct resource_handle *vfs_clone_handle(struct resource_handle *src) {
	if (src == NULL) {
		return NULL;
	}

	struct resource_handle *dst =
		kmalloc(sizeof(struct resource_handle), 'HSRV');
	if (dst == NULL) {
		return NULL;
	}

	memcpy(dst, src, sizeof(struct resource_handle));

	if (dst->res->ops.clone != NULL) {
		dst->res->ops.clone(dst);
	}

	resource_ref(dst->res);

	return dst;
}

struct resource_handle *vfs_open_resource(struct resource *res, int flags) {
	if (res == NULL) {
		return NULL;
	}

	struct resource_handle *handle =
		kmalloc(sizeof(struct resource_handle), 'HSRV');

	if (handle == NULL) {
		return NULL;
	}

	handle->node = NULL;
	handle->res = res;
	handle->position = 0;
	handle->flags = flags & FILE_STATUS_FLAGS_MASK;
	resource_ref(handle->res);

	return handle;
}

int vfs_get_fd_for_process(struct process *proc) {
	if (proc == NULL) {
		return -EBADF;
	}

	for (int i = 0; i < MAX_RESOURCE_HANDLES; i++) {
		if (proc->res_handles[i] == NULL) {
			return i;
		}
	}

	return -EMFILE;
}

struct resource_handle *vfs_get_handle_for_fd(struct process *proc, int fd) {
	if (proc == NULL) {
		return NULL;
	}

	if (fd < 0 || fd >= MAX_RESOURCE_HANDLES) {
		return NULL;
	}

	mutex_acquire(&proc->lock);
	struct resource_handle *handle = proc->res_handles[fd];
	mutex_release(&proc->lock);

	return handle;
}

// TODO: Add validate pointer checks for paths and other c strings passed to us.
int syscall_openat(void *ctx, int dir_fd, const char *pathname, int flags,
				   mode_t mode) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct vfs_node *root = running_proc->root_node;
	struct vfs_node *base = NULL;

	if (pathname[0] == '/') {
		base = root;
	} else if (dir_fd == AT_FDCWD) {
		base = running_proc->cwd_node;
	} else {
		struct resource_handle *dir_handle =
			vfs_get_handle_for_fd(running_proc, dir_fd);

		if (dir_handle == NULL) {
			return -EBADF;
		}

		if (!S_ISDIR(dir_handle->res->stat.st_mode)) {
			return -ENOTDIR;
		}

		base = dir_handle->node;
	}

	if (base == NULL) {
		return -ENOENT;
	}

	if ((flags & O_CREAT) != 0) {
		if ((flags & O_DIRECTORY) != 0) {
			if ((flags & (O_WRONLY | O_RDWR | O_TRUNC)) != 0) {
				return -EISDIR;
			}
			mode = (mode & 01777) | S_IFDIR;
		} else {
			// strip off special bits so the caller can't do any funny business
			mode = (mode & 07777) | S_IFREG;
		}
	}

	struct resource_handle *handle = NULL;
	int ret = vfs_open(root, base, pathname, flags, mode, &handle);
	if (ret < 0) {
		return ret;
	}

	mutex_acquire(&running_proc->lock);

	ret = vfs_get_fd_for_process(running_proc);
	if (ret < 0) {
		mutex_release(&running_proc->lock);
		vfs_close(handle);
		return ret;
	}

	running_proc->res_handles[ret] = handle;

	mutex_release(&running_proc->lock);

	return ret;
}

int syscall_statat(void *ctx, int dir_fd, const char *path, int flags,
				   struct stat *statbuf) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, statbuf,
							   sizeof(struct stat))) {
		return -EFAULT;
	}

	struct vfs_node *root = running_proc->root_node;
	struct vfs_node *base = NULL;

	if (path[0] == '/') {
		base = root;
	} else if (dir_fd == AT_FDCWD) {
		base = running_proc->cwd_node;
	} else {
		struct resource_handle *dir_handle =
			vfs_get_handle_for_fd(running_proc, dir_fd);

		if (dir_handle == NULL) {
			return -EBADF;
		}

		if ((flags & AT_EMPTY_PATH) != 0 && strlen(path) == 0) {
			mutex_acquire(&dir_handle->res->lock);
			*statbuf = dir_handle->res->stat;
			mutex_release(&dir_handle->res->lock);
			return 0;
		}

		if (!S_ISDIR(dir_handle->res->stat.st_mode)) {
			return -ENOTDIR;
		}

		base = dir_handle->node;
	}

	if (base == NULL) {
		return -ENOENT;
	}

	struct vfs_node *node = NULL;
	int ret = vfs_path_to_node(
		root, base, path, (flags & AT_SYMLINK_NOFOLLOW) != 0 ? O_NOFOLLOW : 0,
		0, &node);
	if (ret < 0) {
		return ret;
	}

	mutex_acquire(&node->res->lock);
	*statbuf = node->res->stat;
	mutex_release(&node->res->lock);
	return ret;
}

ssize_t syscall_readlinkat(void *ctx, int dir_fd, const char *path,
						   void *buffer, size_t max_size) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, buffer, max_size)) {
		return -EFAULT;
	}

	struct vfs_node *root = running_proc->root_node;
	struct vfs_node *base = NULL;

	if (path[0] == '/') {
		base = root;
	} else if (dir_fd == AT_FDCWD) {
		base = running_proc->cwd_node;
	} else {
		struct resource_handle *dir_handle =
			vfs_get_handle_for_fd(running_proc, dir_fd);

		if (dir_handle == NULL) {
			return -EBADF;
		}

		if (strlen(path) == 0) {
			if (dir_handle->res == NULL ||
				dir_handle->res->ops.readlink == NULL) {
				return -EINVAL;
			}
			return dir_handle->res->ops.readlink(dir_handle->res, buffer,
												 max_size);
		}

		if (!S_ISDIR(dir_handle->res->stat.st_mode)) {
			return -ENOTDIR;
		}

		base = dir_handle->node;
	}

	if (base == NULL) {
		return -ENOENT;
	}

	return vfs_readlink(root, base, path, buffer, max_size);
}

int syscall_unlinkat(void *ctx, int dir_fd, const char *path, int flags) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct vfs_node *root = running_proc->root_node;
	struct vfs_node *base = NULL;

	if (path[0] == '/') {
		base = root;
	} else if (dir_fd == AT_FDCWD) {
		base = running_proc->cwd_node;
	} else {
		struct resource_handle *dir_handle =
			vfs_get_handle_for_fd(running_proc, dir_fd);
		if (dir_handle == NULL) {
			return -EBADF;
		}
		if (!S_ISDIR(dir_handle->res->stat.st_mode)) {
			return -ENOTDIR;
		}
		base = dir_handle->node;
	}

	if (base == NULL) {
		return -ENOENT;
	}

	return vfs_unlink(root, base, path, flags);
}

ssize_t syscall_read(void *ctx, int fd, void *buffer, size_t count) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, buffer, count)) {
		return -EFAULT;
	}

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);

	if (handle == NULL) {
		return -EBADF;
	}

	return vfs_read(handle, buffer, count);
}

ssize_t syscall_write(void *ctx, int fd, const void *buffer, size_t count) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, (void *)buffer,
							   count)) {
		return -EFAULT;
	}

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);

	if (handle == NULL) {
		return -EBADF;
	}

	return vfs_write(handle, buffer, count);
}

ssize_t syscall_seek(void *ctx, int fd, off_t offset, int whence) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);

	if (handle == NULL) {
		return -EBADF;
	}

	return vfs_seek(handle, offset, whence);
}

ssize_t syscall_ioctl(void *ctx, int fd, uint64_t request, uintptr_t arg) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);
	if (handle == NULL) {
		return -EBADF;
	}

	return vfs_ioctl(handle, request, arg);
}

int syscall_close(void *ctx, int fd) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (fd < 0 || fd >= MAX_RESOURCE_HANDLES) {
		return -EBADF;
	}

	mutex_acquire(&running_proc->lock);
	struct resource_handle *handle = running_proc->res_handles[fd];
	running_proc->res_handles[fd] = NULL;
	mutex_release(&running_proc->lock);

	if (handle == NULL) {
		return -EBADF;
	}

	return vfs_close(handle);
}

int syscall_getcwd(void *ctx, char *buf, size_t size) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, buf, size)) {
		return -EFAULT;
	}

	return vfs_node_to_absolute_path(running_proc->cwd_node, buf, size);
}

ssize_t syscall_readdir(void *ctx, int fd, void *buffer, size_t length) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, buffer, length)) {
		return -EFAULT;
	}

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);
	if (handle == NULL) {
		return -EBADF;
	}

	return vfs_readdir(handle, buffer, length);
}

int syscall_chdir(void *ctx, const char *path) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct vfs_node *new_cwd_node = NULL;

	int ret = vfs_path_to_node(running_proc->root_node, running_proc->cwd_node,
							   path, 0, 0, &new_cwd_node);

	if (ret < 0) {
		return ret;
	}

	if (new_cwd_node->res != NULL &&
		!S_ISDIR(new_cwd_node->res->stat.st_mode)) {
		return -ENOTDIR;
	}

	__atomic_store_n(&running_proc->cwd_node, new_cwd_node, __ATOMIC_SEQ_CST);
	return 0;
}

int syscall_fcntl(void *ctx, int fd, int request, uintptr_t arg) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);
	if (handle == NULL) {
		return -EBADF;
	}

	switch (request) {
		case F_DUPFD: {
			struct resource_handle *cloned_handle = vfs_clone_handle(handle);
			if (cloned_handle == NULL) {
				return -ENOMEM;
			}
			mutex_acquire(&running_proc->lock);

			int ret = vfs_get_fd_for_process(running_proc);
			if (ret < 0) {
				mutex_release(&running_proc->lock);
				vfs_close(cloned_handle);
				return ret;
			}
			cloned_handle->flags |= (int)arg & FILE_DESCRIPTOR_FLAGS_MASK;
			cloned_handle->flags &= ~O_CLOEXEC;
			running_proc->res_handles[ret] = cloned_handle;

			mutex_release(&running_proc->lock);
			return ret;
		}
		case F_DUPFD_CLOEXEC: {
			struct resource_handle *cloned_handle = vfs_clone_handle(handle);
			if (cloned_handle == NULL) {
				return -ENOMEM;
			}
			mutex_acquire(&running_proc->lock);

			int ret = vfs_get_fd_for_process(running_proc);
			if (ret < 0) {
				mutex_release(&running_proc->lock);
				vfs_close(cloned_handle);
				return ret;
			}
			cloned_handle->flags |= (int)arg & FILE_DESCRIPTOR_FLAGS_MASK;
			cloned_handle->flags |= O_CLOEXEC;
			running_proc->res_handles[ret] = cloned_handle;

			mutex_release(&running_proc->lock);
			return ret;
		}
		case F_GETFD: {
			return (handle->flags & O_CLOEXEC) != 0 ? O_CLOEXEC : 0;
		}
		case F_SETFD: {
			if (((int)arg & FD_CLOEXEC) != 0) {
				handle->flags |= O_CLOEXEC;
			} else {
				handle->flags &= ~O_CLOEXEC;
			}
			return 0;
		}
		case F_GETFL: {
			return handle->flags;
		}
		case F_SETFL: {
			handle->flags = (int)arg;
			return 0;
		}
		default:
			return -EINVAL;
	}
}

int syscall_dup3(void *ctx, int oldfd, int newfd, int flags) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (oldfd == newfd) {
		return -EINVAL;
	}

	if (newfd < 0 || newfd >= MAX_RESOURCE_HANDLES) {
		return -EBADF;
	}

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, oldfd);

	if (handle == NULL) {
		return -EBADF;
	}

	struct resource_handle *cloned_handle = vfs_clone_handle(handle);
	if (cloned_handle == NULL) {
		return -ENOMEM;
	}

	cloned_handle->flags =
		(cloned_handle->flags & ~FILE_DESCRIPTOR_FLAGS_MASK) |
		(flags & FILE_DESCRIPTOR_FLAGS_MASK);

	mutex_acquire(&running_proc->lock);
	struct resource_handle *existing_handle = running_proc->res_handles[newfd];
	running_proc->res_handles[newfd] = cloned_handle;
	mutex_release(&running_proc->lock);

	if (existing_handle != NULL) {
		vfs_close(existing_handle);
	}

	return newfd;
}

int syscall_fsync(void *ctx, int fd) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	struct resource_handle *handle = vfs_get_handle_for_fd(running_proc, fd);
	if (handle == NULL) {
		return -EBADF;
	}

	return pc_flush_resource(handle->res);
}
