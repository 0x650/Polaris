#include <asm/asm.h>
#include <debug/debug.h>
#include <dev/fb.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <limine.h>
#include <mm/mminit.h>
#include <sched/sched.h>
#include <sched/timer.h>
#include <stdint.h>
#include <sys/acpi.h>
#include <sys/isr.h>
#include <sys/smp.h>

[[gnu::used, gnu::section(".limine_requests")]]
static volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

[[gnu::used, gnu::section(".limine_requests_start")]]
static volatile uint64_t limine_requests_start_marker[] =
	LIMINE_REQUESTS_START_MARKER;

[[gnu::used, gnu::section(".limine_requests_end")]]
static volatile uint64_t limine_requests_end_marker[] =
	LIMINE_REQUESTS_END_MARKER;

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_executable_file_request executable_file_request =
	{.id = LIMINE_EXECUTABLE_FILE_REQUEST_ID, .revision = 0};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_module_request module_request = {
	.id = LIMINE_MODULE_REQUEST_ID, .revision = 0};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_date_at_boot_request date_at_boot_request = {
	.id = LIMINE_DATE_AT_BOOT_REQUEST_ID, .revision = 0};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_framebuffer_request framebuffer_request = {
	.id = LIMINE_FRAMEBUFFER_REQUEST_ID, .revision = 0};

uint8_t nmi_state = 0;
void nmi_vector(registers_t *reg) {
	if ((nmi_state & (1 << 0)) == (1 << 0)) {
		for (;;) {
			halt();
		}
	} else {
		panic_(__FILE__, __LINE__, reg->rip, reg->rbp, "Unexpected NMI");
	}
}

struct handover handover = {0};

void arch_entry(void) {
	if (framebuffer_request.response != NULL &&
		framebuffer_request.response->framebuffer_count > 0) {
		struct limine_framebuffer *framebuffer =
			framebuffer_request.response->framebuffers[0];

		fb_init(framebuffer->address, framebuffer->width, framebuffer->height,
				framebuffer->pitch, framebuffer->red_mask_size,
				framebuffer->red_mask_shift, framebuffer->green_mask_size,
				framebuffer->green_mask_shift, framebuffer->blue_mask_size,
				framebuffer->blue_mask_shift);
	}

	kprintf("Hello x86_64!\r\n");

	isr_install();
	isr_register_handler(2, nmi_vector);

	phys_init();
	virt_init();

	acpi_init();

	smp_init();

	elf_init_kernel_symbols(
		executable_file_request.response->executable_file->address);

	time_at_boot = date_at_boot_request.response->timestamp;

	if (module_request.response != NULL &&
		module_request.response->module_count > 0) {
		handover.ramdisk_address = module_request.response->modules[0]->address;
		handover.ramdisk_size = module_request.response->modules[0]->size;
	}

	sched_init(&handover);

	sti();
	for (;;) {
		halt();
	}
}
