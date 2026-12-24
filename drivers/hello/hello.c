#include <debug/debug.h>
#include <klibc/elf.h>

void driver_exit(struct loaded_module *module) {
  kprintf("Good bye curel world\r\n");
}

int driver_entry(struct loaded_module *module) {
  kprintf("Hello kernel module world!\r\n");

  module->exit = driver_exit;

  return 0;
}
