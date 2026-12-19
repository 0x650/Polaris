#include <asm/asm.h>
#include <dev/ps2.h>
#include <errno.h>
#include <io/ports.h>
#include <klibc/mem.h>
#include <sched/event.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <sys/apic.h>
#include <sys/isr.h>
#include <vfs/devtmpfs.h>
#include <vfs/poll.h>
#include <vfs/resource.h>

// TODO: Proper module system.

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
static bool new_input = false;
static struct event keyboard_event = {0};

static ssize_t keyboard_dev_read(struct resource *this,
								 struct resource_handle *handle, void *buf,
								 size_t count, off_t offset) {
	(void)this;
	(void)offset;
	if (count < 2) {
		return -EINVAL;
	}

	mutex_acquire(&this->lock);

	ssize_t ret = 0;
	if (!__atomic_load_n(&new_input, __ATOMIC_ACQUIRE)) {
		mutex_release(&this->lock);
		if (handle->flags & O_NONBLOCK) {
			return -EAGAIN;
		}
		event_reset(&keyboard_event);
		event_wait(&keyboard_event);
		mutex_acquire(&this->lock);
	}

	new_input = false;
	uint8_t data[2] = {0};
	data[0] = ps2_read();
	ret = 1;

	if (data[0] == 0xe0) {
		if (!new_input) {
			mutex_release(&this->lock);
			if (handle->flags & O_NONBLOCK) {
				return -EAGAIN;
			}
			event_reset(&keyboard_event);
			event_wait(&keyboard_event);
			mutex_acquire(&this->lock);
		}

		new_input = false;
		data[1] = ps2_read();
		ret = 2;
	}

	memcpy(buf, data, ret);
	mutex_release(&this->lock);
	return ret;
}

static short keyboard_dev_poll(struct resource *res, struct poll_table *table,
							   short events) {
	(void)res;
	poll_wait(table, &keyboard_resource->event);

	short revents = 0;

	mutex_acquire(&res->lock);
	if (new_input) {
		revents |= POLLIN;
	}
	mutex_release(&res->lock);

	// Keyboard is never writable
	revents &= ~POLLOUT;

	return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

static void keyboard_interrupt_handler(registers_t *r) {
	(void)r;
	new_input = true;
	event_trigger(&keyboard_event);
	poll_event_trigger(&keyboard_resource->event);
	apic_eoi();
}

void ps2_init(void) {
	// Disable primary and secondary PS/2 ports
	ps2_write(0x64, 0xad);
	ps2_write(0x64, 0xa7);

	uint8_t ps2_config = ps2_read_config();
	// Enable keyboard interrupt and keyboard scancode translation
	ps2_config |= (1 << 0) | (1 << 6);
	// Enable mouse interrupt if any
	if ((ps2_config & (1 << 5)) != 0) {
		ps2_config |= (1 << 1);
	}
	ps2_write_config(ps2_config);

	// Enable keyboard port
	ps2_write(0x64, 0xae);

	keyboard_resource = resource_create(sizeof(struct ps2_keyboard), 'BYEK');
	if (keyboard_resource != NULL) {
		keyboard_resource->res.ops.read = keyboard_dev_read;
		keyboard_resource->res.ops.poll = keyboard_dev_poll;

		devtmpfs_add_device((struct resource *)keyboard_resource,
							"ps2keyboard");
		resource_unref((struct resource *)keyboard_resource);
	}

	isr_register_handler(64, keyboard_interrupt_handler);
	ioapic_redirect_irq(1, 64);
}
