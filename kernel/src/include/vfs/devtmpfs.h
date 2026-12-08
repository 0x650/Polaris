#ifndef DEVTMPFS_H
#define DEVTMPFS_H

#include <vfs/resource.h>

void devtmpfs_init(void);
int devtmpfs_add_device(struct resource *res, const char *name);
int devtmpfs_remove_device(const char *name);

#endif
