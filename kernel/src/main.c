#include <asm/asm.h>
#include <debug/debug.h>
#include <dev/fb.h>
#include <dev/streams.h>
#include <dev/tty/console.h>
#include <dev/tty/pty.h>
#include <errno.h>
#include <handover.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <mm/alloc.h>
#include <mm/mmap.h>
#include <mm/virt.h>
#include <sched/event.h>
#include <sched/process.h>
#include <sched/timer.h>
#include <sys/prcb.h>
#include <sys/syscall.h>
#include <vfs/devtmpfs.h>
#include <vfs/ramdisk.h>
#include <vfs/tmpfs.h>
#include <vfs/vfs.h>

struct utsname system_uname = {
	.sysname = "Polaris",
	.nodename = "localhost",
	.release = "0.1.0",
	.version = "We are so back. " __DATE__ " " __TIME__,
#if defined(__x86_64__)
	.machine = "x86_64",
#endif
};

static const char *drivers_to_load[] = {
	"/stand/modules/ps2.ko", "/stand/modules/pci.ko", "/stand/modules/part.ko",
	"/stand/modules/nvme.ko", "/stand/modules/lwext4.ko"};

#define DRIVER_LIST_COUNT (sizeof(drivers_to_load) / sizeof(drivers_to_load[0]))

int syscall_uname(void *ctx, struct utsname *buf) {
	(void)ctx;

	struct thread *running_thread = sched_get_running_thread();
	struct process *running_proc = running_thread->mother_proc;

	if (!virt_validate_pointer(running_proc->addr_space, buf,
							   sizeof(struct utsname))) {
		return -EFAULT;
	}

	*buf = system_uname;
	return 0;
}

void kernel_main(struct handover *handover) {
	cli();
	kprintf("Hello I am %s running on processor %zu\r\n",
			sched_get_running_thread()->mother_proc->name,
			prcb_query_current_processor()->processor_id);
	sti();

	tmpfs_init();
	devtmpfs_init();

	int ret = vfs_mount(NULL, NULL, "/", "tmpfs");
	if (ret < 0) {
		PANIC("Failed to mount \"/\" %d\r\n", ret);
	}

	struct vfs_node *dev_node = NULL;
	ret = vfs_path_to_node(NULL, NULL, "/dev", O_CREAT, S_IFDIR | 0755,
						   &dev_node);
	if (ret < 0) {
		PANIC("Failed to create \"/dev\" %d\r\n", ret);
	}

	vfs_mount(NULL, NULL, "/dev", "devtmpfs");
	if (ret < 0) {
		PANIC("Failed to mount \"/dev\" %d\r\n", ret);
	}

	struct vfs_node *tmp_node = NULL;
	vfs_path_to_node(NULL, NULL, "/tmp", O_CREAT, S_IFDIR | 0755, &tmp_node);
	vfs_mount(NULL, NULL, "/tmp", "tmpfs");

	streams_init();
	console_init();
	pty_init();
	fbdev_init();

	if (handover->ramdisk_address == NULL || handover->ramdisk_size == 0) {
		PANIC("No ramdisk was provided\r\n");
	}

	ramdisk_load(handover->ramdisk_address, handover->ramdisk_size);

	for (size_t i = 0; i < DRIVER_LIST_COUNT; i++) {
		ret = elf_load_kernel_module(drivers_to_load[i]);
		if (ret < 0) {
			kprintf("Failed to load %s %d\r\n", drivers_to_load[i], ret);
		}
	}

	struct vfs_node *mnt_node = NULL;

	ret = vfs_path_to_node(NULL, NULL, "/mnt", O_CREAT, S_IFDIR | 0755,
						   &mnt_node);

	if (ret < 0) {
		kprintf("Failed to create /mnt %d\r\n", ret);
	} else {
		ret = vfs_mount(NULL, "/dev/nvme0n1p3", "/mnt", "ext2");

		if (ret < 0) {
			kprintf("Failed to mount nvme0n1p3 on /mnt: %d\r\n", ret);
			vfs_destroy_node(mnt_node);
			mnt_node = NULL;
		}
	}

	if (mnt_node != NULL) {
		ret = vfs_switch_root(mnt_node);
		if (ret < 0) {
			kprintf("Failed to switch root mount: %d\r\n", ret);
		}
	}

	struct address_space *init_address_space = virt_new_address_space();
	if (init_address_space == NULL) {
		PANIC("Failed to create init process address space\r\n");
	}

	init_process = process_new_given_address_space(
		"init", sched_get_running_thread()->mother_proc, init_address_space);
	if (init_process == NULL) {
		PANIC("Failed to create init process\r\n");
	}

	char *init_paths[] = {
		"/user.elf",	  "/init", "/bin/init", "/usr/bin/init", "/sbin/init",
		"/usr/sbin/init", "/sh",   "/bin/sh",	"/usr/bin/sh",	 NULL};

	struct resource_handle *init_handle = NULL;
	for (size_t i = 0; init_paths[i] != NULL; i++) {
		ret = vfs_open(NULL, NULL, init_paths[i], O_RDONLY, 0, &init_handle);
		if (ret >= 0) {
			break;
		}
	}

	if (init_handle == NULL) {
		PANIC("Failed to find init binary to run");
	}

	const char *ld_path = NULL;

	struct auxval init_auxv = {0};
	ret = elf_load_user_binary(init_address_space, init_handle->res, &init_auxv,
							   0, &ld_path);

	uintptr_t entry_point = init_auxv.at_entry;

	if (ret < 0) {
		PANIC("Failed to load init binary: %d", ret);
	}

	if (ld_path != NULL) {
		struct auxval ld_auxv = {0};
		struct resource_handle *ld_handle = NULL;
		ret = vfs_open(NULL, NULL, ld_path, O_RDONLY, 0, &ld_handle);
		if (ret < 0) {
			PANIC("Failed to find init binary loader %s", ld_path);
		}

		ret = elf_load_user_binary(init_address_space, ld_handle->res, &ld_auxv,
								   0x40000000, &ld_path);
		if (ret < 0) {
			PANIC("Failed to load init binary loader");
		}

		kfree(ld_path, 'DLFE');

		entry_point = ld_auxv.at_entry;

		vfs_close(ld_handle);
	}

	ret = mmap_map_anon_range(init_address_space, VIRT_USER_STACK_ADDRESS,
							  VIRT_USER_STACK_SIZE, PROT_WRITE | PROT_READ,
							  MAP_PRIVATE, true);
	if (ret < 0) {
		PANIC("Failed to map stack for init thread");
	}

	char *argv[] = {"init", NULL};
	char *envp[] = {"HOME=/", "TERM=linux", NULL};

	uintptr_t sp = 0;
	ret = virt_setup_stack_for_exec(init_address_space, VIRT_USER_STACK_ADDRESS,
									VIRT_USER_STACK_SIZE, argv, envp,
									&init_auxv, &sp);

	if (ret < 0) {
		PANIC("Failed to setup stack for init thread");
	}

	struct thread *init_thread =
		thread_new_user_thread(init_process, entry_point, 0, sp, 0);
	if (init_thread == NULL) {
		PANIC("Failed to create init thread");
	}

	struct resource_handle *console_handle = NULL;
	ret = vfs_open(NULL, NULL, "/dev/console", O_RDWR, 0, &console_handle);
	if (ret < 0) {
		PANIC("Failed to open console device");
	}

	init_process->res_handles[0] = console_handle;
	init_process->res_handles[1] = console_handle;
	init_process->res_handles[2] = console_handle;

	init_process->executable_handle = init_handle;

	sched_enqueue_new_thread(init_thread);

	thread_exit();
}
