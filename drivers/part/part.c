#include "part.h"
#include <debug/debug.h>
#include <errno.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <klibc/printf.h>
#include <mm/alloc.h>
#include <vfs/devtmpfs.h>

ssize_t partition_read(struct resource *_this, struct resource_handle *handle,
					   void *buf, size_t count, off_t loc) {
	struct partition_device *this = (struct partition_device *)_this;

	if ((loc + count) >= (this->sectors * this->lba_size)) {
		return -EINVAL;
	}

	return this->root->ops.read(this->root, handle, buf, count,
								loc + this->start * this->lba_size);
}

ssize_t partition_write(struct resource *_this, struct resource_handle *handle,
						const void *buf, size_t count, off_t loc) {
	struct partition_device *this = (struct partition_device *)_this;

	if ((loc + count) >= (this->sectors * this->lba_size)) {
		return -EINVAL;
	}

	return this->root->ops.write(this->root, handle, buf, count,
								 loc + this->start * this->lba_size);
}

int partition_enumerate_gpt(struct resource *res, char *root_name) {
	uint16_t block_size = res->stat.st_blksize;
	struct gpt_header header = {0};
	off_t loc = 512;

	int ret = res->ops.read(res, NULL, &header, sizeof(struct gpt_header), loc);
	if (ret < 0) {
		return ret;
	}

	loc += 512;

	if (strncmp(header.signature, "EFI PART", 8)) {
		return -EINVAL;
	}

	if (header.size < 92) {
		return -EINVAL;
	}

	if (header.size > res->stat.st_size) {
		return -EINVAL;
	}

	if (header.header_lba != 1) {
		return -EINVAL;
	}

	if (header.first_usable > header.last_usable) {
		kprintf("part: wtf?\r\n");
		return -EINVAL;
	}

	struct gpt_entry entry = {0};
	loc = header.entry_array_lba_start * 512;
	for (uint32_t i = 0; i < header.entry_count; i++) {
		res->ops.read(res, NULL, &entry, sizeof(struct gpt_entry), loc);
		loc += sizeof(struct gpt_entry);
		if (entry.uni_low == 0 && entry.uni_hi == 0) {
			continue;
		}
		if (entry.attr & (GPT_DONT_MOUNT | GPT_LEGACY)) {
			continue;
		}
		struct partition_device *part_dev =
			resource_create(sizeof(struct partition_device), 'TRAP');
		part_dev->root = res;
		part_dev->lba_size = block_size;
		part_dev->start = entry.start;
		part_dev->sectors = entry.end - entry.start;
		part_dev->res.stat.st_blksize = block_size;
		part_dev->res.stat.st_size = part_dev->sectors * block_size;
		part_dev->res.stat.st_blocks = part_dev->sectors;
		part_dev->res.stat.st_mode = 0666 | S_IFBLK;

		part_dev->res.ops.read = partition_read;
		part_dev->res.ops.write = partition_write;

		char dev_name[32] = {0};
		snprintf_(dev_name, sizeof(dev_name), "%sp%d", root_name, i + 1);

		kprintf("%s: Starting from %u to %u\n", dev_name, part_dev->start,
				part_dev->start + part_dev->sectors);
		devtmpfs_add_device((struct resource *)part_dev, dev_name, NULL);
	}

	return 0;
}

static int partition_enumerate_mbr(struct resource *res, char *root_name) {
	uint16_t mbr_magic = 0;
	uint16_t block_size = res->stat.st_blksize;

	int ret = res->ops.read(res, NULL, &mbr_magic, 2, 510);
	if (ret < 0) {
		return ret;
	}

	if (mbr_magic != MBR_MAGIC) {
		return -EINVAL;
	}

	struct mbr_entry entries[4] = {0};
	res->ops.read(res, NULL, entries, sizeof(struct mbr_entry) * 4,
				  MBR_ENTRY_OFFSET);

	for (int i = 0; i < 4; i++) {
		if (entries[i].type == 0) {
			continue;
		}

		struct partition_device *part_dev =
			resource_create(sizeof(struct partition_device), 'TRAP');
		part_dev->root = res;
		part_dev->lba_size = block_size;
		part_dev->start = entries[i].lba_start;
		part_dev->sectors = entries[i].lba_size;
		part_dev->res.stat.st_blksize = block_size;
		part_dev->res.stat.st_size = entries[i].lba_size * block_size;
		part_dev->res.stat.st_blocks = entries[i].lba_size;
		part_dev->res.ops.read = partition_read;
		part_dev->res.ops.write = partition_write;
		part_dev->res.stat.st_mode = 0666 | S_IFBLK;

		char dev_name[32] = {0};
		snprintf_(dev_name, sizeof(dev_name), "%sp%d", root_name, i + 1);

		kprintf("%s: Starting from %u to %u\n", dev_name, part_dev->start,
				part_dev->start + part_dev->sectors);
		devtmpfs_add_device((struct resource *)part_dev, dev_name, NULL);
	}

	return 0;
}

void partition_enumerate(struct resource *res, char *root_name) {
	if (res == NULL)
		return;

	if (root_name == NULL)
		return;

	int ret = partition_enumerate_gpt(res, root_name);

	if (!(ret < 0)) {
		kprintf("part: %s is a GPT drive!\r\n", root_name);
		return;
	}

	kprintf("part: GPT enumeration failed: %d\r\n", ret);

	ret = partition_enumerate_mbr(res, root_name);
	if (!(ret < 0)) {
		kprintf("part: %s is a MBR drive!\r\n", root_name);
		kprintf("part: This might not work since I have not tested it "
				"extensively\r\n");
		return;
	}

	kprintf("part: MBR enumeration failed: %d\r\n", ret);

	kprintf("part: %s possibly unitialized drive?\r\n", root_name);
}

void driver_entry(struct loaded_module *module) {
	return;
}
