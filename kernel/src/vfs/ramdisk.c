#include <debug/debug.h>
#include <klibc/mem.h>
#include <vfs/ramdisk.h>
#include <vfs/vfs.h>

static inline uint64_t oct2int(const char *str, size_t len) {
	uint64_t value = 0;
	while (*str && len > 0) {
		value = value * 8 + (*str++ - '0');
		len--;
	}
	return value;
}

void ramdisk_load(void *ramdisk, size_t length) {
	struct ustar_header *current_file = ramdisk;
	char *name_override = NULL;

	while (strncmp(current_file->magic, "ustar", 5) == 0 &&
		   (uintptr_t)current_file < (uintptr_t)ramdisk + length) {

		char *name = current_file->name;
		char *link_name = current_file->link_name;
		if (name_override != NULL) {
			name = name_override;
			name_override = NULL;
		}

		uint64_t mode = oct2int(current_file->mode, sizeof(current_file->mode));
		uint64_t size = oct2int(current_file->size, sizeof(current_file->size));
		uint64_t mtime =
			oct2int(current_file->mtime, sizeof(current_file->mtime));

		if (strcmp(name, "./") == 0) {
			current_file = (void *)current_file + 512 + ALIGN_UP(size, 512);
			continue;
		}

		struct resource_handle *handle = NULL;
		int ret = 0;
		switch (current_file->type) {
			case TAR_FILE_TYPE_NORMAL: {
				ret = vfs_open(NULL, NULL, name, O_RDWR | O_CREAT,
							   mode | S_IFREG, &handle);
				if (ret < 0) {
					kprintf("ramdisk: Failed to create file %s: %d\r\n", name,
							ret);
					break;
				}
				vfs_write(handle, (void *)current_file + 512, size);

				handle->res->stat.st_mtim =
					(struct timespec){.tv_sec = mtime, .tv_nsec = 0};

				vfs_close(handle);
				break;
			}
			case TAR_FILE_TYPE_DIRECTORY: {
				ret =
					vfs_open(NULL, NULL, name, O_RDONLY | O_DIRECTORY | O_CREAT,
							 mode | S_IFDIR, &handle);
				if (ret < 0) {
					kprintf("ramdisk: Failed to create directory %s: %d\r\n",
							name, ret);
				}
				vfs_close(handle);
				break;
			}
			case TAR_FILE_TYPE_SYMLINK:
				ret = vfs_symlink(NULL, NULL, link_name, name);
				if (ret < 0) {
					kprintf(
						"ramdisk: Failed to create symlink %s -> %s: %d\r\n",
						name, link_name, ret);
				}
				break;
			case TAR_FILE_TYPE_GNU_LONG_PATH:
				name_override = (void *)current_file + 512;
				name_override[size] = 0;
				break;
		}

		current_file = (void *)current_file + 512 + ALIGN_UP(size, 512);
	}

	phys_reclaim_memory(ramdisk, length);
}
