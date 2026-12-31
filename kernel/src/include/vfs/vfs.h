#ifndef VFS_H
#define VFS_H

#include <dirent.h>
#include <klibc/llist.h>
#include <locks/mutex.h>
#include <sched/process.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <vfs/resource.h>

struct vfs_filesystem;

struct vfs_node {
	struct mutex lock;
	char *name;

	struct vfs_node *parent;
	struct vfs_node *mount;

	struct resource *res;
	struct vfs_filesystem *fs;

	bool populated;

	size_t child_nodes_count;
	llist_t child_nodes;
	llist_node_t links;
};

struct vfs_filesystem {
	void (*populate)(struct vfs_filesystem *, struct vfs_node *);
	struct vfs_node *(*create)(struct vfs_filesystem *, struct vfs_node *,
							   const char *, mode_t);
	struct vfs_node *(*symlink)(struct vfs_filesystem *fs,
								struct vfs_node *parent, const char *name,
								const char *target);
};

struct filesystem {
	const char *name;
	int (*mount)(struct vfs_node *, const char *, struct vfs_node **);
};

extern struct vfs_node *vfs_root;

static char *vfs_get_name_from_path(const char *path) {
	char *end = (char *)path;
	while (*end++)
		;

	while (end != path) {
		if (*(--end) == '/') {
			return end + 1;
		}
	}

	return (char *)path;
}

struct vfs_node *vfs_create_node_(const char *name, struct vfs_node *parent);
struct vfs_node *vfs_create_node(const char *name, struct vfs_node *parent);
void vfs_destroy_node(struct vfs_node *node);
void vfs_dump_node(struct vfs_node *node);
int vfs_path_to_node(struct vfs_node *root_node, struct vfs_node *cwd_node,
					 const char *path, int flags, mode_t mode,
					 struct vfs_node **node);
int vfs_mount(struct vfs_node *parent, const char *source, const char *target,
			  const char *filesystem_name);
int vfs_switch_root(struct vfs_node *new_root);

bool vfs_register_filesystem(const char *name, void *fs_mount);

int vfs_symlink(struct vfs_node *root_node, struct vfs_node *cwd_node,
				const char *target, const char *link_path);
ssize_t vfs_readlink(struct vfs_node *root_node, struct vfs_node *cwd_node,
					 const char *path, char *buf, size_t size);

int vfs_open(struct vfs_node *root_node, struct vfs_node *cwd_node,
			 const char *path, int flags, mode_t mode,
			 struct resource_handle **out);
int vfs_close(struct resource_handle *handle);
ssize_t vfs_read(struct resource_handle *handle, void *buffer, size_t length);
ssize_t vfs_write(struct resource_handle *handle, const void *buffer,
				  size_t length);
ssize_t vfs_seek(struct resource_handle *handle, off_t offset, int whence);

struct resource_handle *vfs_clone_handle(struct resource_handle *src);
struct resource_handle *vfs_open_resource(struct resource *res, int flags);

int vfs_get_fd_for_process(struct process *proc);
struct resource_handle *vfs_get_handle_for_fd(struct process *proc, int fd);

int syscall_openat(void *ctx, int dir_fd, const char *pathname, int flags,
				   mode_t mode);
int syscall_statat(void *ctx, int dir_fd, const char *path, int flags,
				   struct stat *statbuf);
ssize_t syscall_readlinkat(void *ctx, int dir_fd, const char *path,
						   void *buffer, size_t max_size);
int syscall_unlinkat(void *ctx, int dir_fd, const char *path, int flags);
ssize_t syscall_read(void *ctx, int fd, void *buffer, size_t count);
ssize_t syscall_write(void *ctx, int fd, const void *buffer, size_t count);
ssize_t syscall_seek(void *ctx, int fd, off_t offset, int whence);
ssize_t syscall_ioctl(void *ctx, int fd, uint64_t request, uintptr_t arg);
int syscall_fcntl(void *ctx, int fd, int request, uintptr_t arg);
int syscall_close(void *ctx, int fd);
int syscall_getcwd(void *ctx, char *buf, size_t size);
ssize_t syscall_readdir(void *ctx, int fd, void *buffer, size_t length);
int syscall_chdir(void *ctx, const char *path);
int syscall_dup3(void *ctx, int oldfd, int newfd, int flags);
int syscall_fsync(void *ctx, int fd);
void syscall_sync(void *ctx);

#endif
