#ifndef HANDOVER_H
#define HANDOVER_H

#include <stddef.h>
#include <stdint.h>

struct handover {
	void *ramdisk_address;
	size_t ramdisk_size;
};

#endif
