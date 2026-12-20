#ifndef DEVTMPFS_H
#define DEVTMPFS_H

#include <vfs/resource.h>

void devtmpfs_init(void);
int devtmpfs_add_device(struct resource *res, const char *name,
						struct vfs_node *parent_node);
int devtmpfs_remove_device(const char *name, struct vfs_node *parent_node);
struct vfs_node *devtmpfs_create_dir(char *name);

#endif
