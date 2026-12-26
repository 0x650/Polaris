#include <asm/asm.h>
#include <debug/debug.h>
#include <dev/ps2.h>
#include <errno.h>
#include <io/ports.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <klibc/ringbuffer.h>
#include <sched/event.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sys/apic.h>
#include <sys/isr.h>
#include <vfs/devtmpfs.h>
#include <vfs/poll.h>
#include <vfs/resource.h>

struct ps2_keyboard {
  struct resource res;
  struct poll_event event;
};

uint8_t ps2_read(void) {
  while ((inb(0x64) & 1) == 0)
    pause();
  return inb(0x60);
}

void ps2_write(uint16_t port, uint8_t value) {
  while ((inb(0x64) & 2) != 0)
    pause();
  outb(port, value);
}

uint8_t ps2_read_config(void) {
  ps2_write(0x64, 0x20);
  return ps2_read();
}

void ps2_write_config(uint8_t value) {
  ps2_write(0x64, 0x60);
  ps2_write(0x60, value);
}

static struct ps2_keyboard *keyboard_resource = NULL;
static struct event keyboard_event = {0};
static struct event keyboard_interrupt_event = {0};

static uint8_t keystrokes[512] = {0};
static struct ringbuffer keystrokes_buffer = {.buffer = keystrokes,
                                              .length = sizeof(keystrokes),
                                              .used = 0,
                                              .read_ptr = 0,
                                              .write_ptr = 0};

static ssize_t keyboard_dev_read(struct resource *this,
                                 struct resource_handle *handle, void *buf,
                                 size_t count, off_t offset) {
  (void)offset;
  if (count == 0) {
    return 0;
  }

  mutex_acquire(&this->lock);

  while (ringbuffer_is_empty(&keystrokes_buffer)) {
    if ((handle->flags & O_NONBLOCK) != 0) {
      mutex_release(&this->lock);
      return -EAGAIN;
    }

    event_reset(&keyboard_event);
    mutex_release(&this->lock);

    event_wait(&keyboard_event);
    mutex_acquire(&this->lock);
  }

  size_t bytes_read = ringbuffer_read(&keystrokes_buffer, buf, count);

  mutex_release(&this->lock);
  return (ssize_t)bytes_read;
}

static short keyboard_dev_poll(struct resource *res, struct poll_table *table,
                               short events) {
  (void)res;
  poll_wait(table, &keyboard_resource->event);

  short revents = 0;

  mutex_acquire(&res->lock);
  if (!ringbuffer_is_empty(&keystrokes_buffer)) {
    revents |= POLLIN;
  }
  mutex_release(&res->lock);

  // Keyboard is never writable
  revents &= ~POLLOUT;

  return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

static void keyboard_interrupt_thread(void) {
  for (;;) {
    event_reset(&keyboard_interrupt_event);

    bool pushed = false;
    while ((inb(0x64) & 1) != 0) {
      uint8_t status = inb(0x64);
      uint8_t data = inb(0x60);

      mutex_acquire(&keyboard_resource->res.lock);
      if (ringbuffer_write(&keystrokes_buffer, &data, 1) > 0) {
        pushed = true;
      }
      mutex_release(&keyboard_resource->res.lock);
    }

    if (pushed) {
      event_trigger(&keyboard_event);
      poll_event_trigger(&keyboard_resource->event);
    }

    event_wait(&keyboard_interrupt_event);
  }
}

static void keyboard_interrupt_handler(registers_t *r) {
  (void)r;
  event_trigger(&keyboard_interrupt_event);
  apic_eoi();
}

void driver_entry(struct loaded_module *module) {
  (void)module;
  // Disable primary and secondary PS/2 ports
  ps2_write(0x64, 0xad);
  ps2_write(0x64, 0xa7);

  uint8_t ps2_config = ps2_read_config();
  // Enable keyboard interrupt and keyboard scancode translation
  ps2_config |= (1 << 0) | (1 << 6);
  ps2_write_config(ps2_config);

  // Enable keyboard port
  ps2_write(0x64, 0xae);

  keyboard_resource = resource_create(sizeof(struct ps2_keyboard), 'BYEK');
  if (keyboard_resource != NULL) {
    keyboard_resource->res.ops.read = keyboard_dev_read;
    keyboard_resource->res.ops.poll = keyboard_dev_poll;

    devtmpfs_add_device((struct resource *)keyboard_resource, "ps2keyboard",
                        NULL);
    resource_unref((struct resource *)keyboard_resource);
  }

  isr_register_handler(64, keyboard_interrupt_handler);
  ioapic_redirect_irq(1, 64);

  struct thread *keyboard_thrd =
      thread_new_interrupt((uintptr_t)keyboard_interrupt_thread, 0);

  if (keyboard_thrd != NULL) {
    sched_enqueue_new_thread(keyboard_thrd);
  }
}
