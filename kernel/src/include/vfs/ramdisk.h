#ifndef RAMDISK_H
#define RAMDISK_H

#define TAR_FILE_TYPE_NORMAL '0'
#define TAR_FILE_TYPE_HARD_LINK '1'
#define TAR_FILE_TYPE_SYMLINK '2'
#define TAR_FILE_TYPE_CHAR_DEV '3'
#define TAR_FILE_TYPE_BLOCK_DEV '4'
#define TAR_FILE_TYPE_DIRECTORY '5'
#define TAR_FILE_TYPE_FIFO '6'
#define TAR_FILE_TYPE_GNU_LONG_PATH 'L'

struct ustar_header {
	char name[100];
	char mode[8];
	char uid[8];
	char gid[8];
	char size[12];
	char mtime[12];
	char checksum[8];
	char type;
	char link_name[100];
	char magic[6];
	char version[2];
	char uname[32];
	char gname[32];
	char dev_major[8];
	char dev_minor[8];
	char prefix[155];
};

void ramdisk_load(void *ramdisk, size_t length);

#endif
