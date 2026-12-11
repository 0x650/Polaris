#include <asm/asm.h>
#include <debug/debug.h>
#include <mm/virt.h>
#include <sched/timer.h>
#include <sys/hpet.h>

static struct hpet_table *hpet_table = NULL;
static struct hpet *hpet = NULL;
static uint32_t clk = 0;

void hpet_init(void) {
	hpet_table = acpi_find_sdt("HPET", 0);
	if (!hpet_table) {
		PANIC("No HPET Found!");
	}
	hpet = virt_phys_to_virt(hpet_table->address.base);

	kprintf("hpet: Found HPET at %p\r\n", (void *)hpet);

	clk = hpet->general_capabilities >> 32;

	// Disable the timer, set the counter to zero and then enable it again
	hpet->general_configuration = 0;
	hpet->main_counter_value = 0;
	hpet->general_configuration = 1;
}

uint64_t hpet_counter_value(void) {
	return hpet->main_counter_value;
}

void hpet_sleep(uint64_t us) {
	bool toggle = int_toggle(false);

	uint64_t target = hpet_counter_value() + (us * 1000000000) / clk;
	while (hpet_counter_value() < target)
		pause();

	int_toggle(toggle);
}

uint64_t timer_get_ns(void) {
	return (hpet_counter_value() * clk) / 1000000;
}
