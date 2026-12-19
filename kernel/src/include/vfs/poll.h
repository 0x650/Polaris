#ifndef POLL_H
#define POLL_H

#include <klibc/llist.h>
#include <locks/spinlock.h>
#include <poll.h>
#include <sched/thread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vfs/resource.h>

#define POLL_INLINE_WAITERS 8

struct poll_table;

struct poll_event {
	struct spinlock lock;
	llist_t waiters;
};

struct poll_waiter {
	struct poll_event *event;
	struct poll_table *table;

	struct poll_waiter *next;
	llist_node_t pe_link;
};

enum poll_table_state {
	POLL_STATE_ARMING = 0,
	POLL_STATE_SLEEPING,
	POLL_STATE_TRIGGERED,
};

struct poll_table {
	struct spinlock lock;
	struct thread *thrd;
	enum poll_table_state state;
	struct poll_waiter *waiters;
	int ret;
};

void poll_event_trigger(struct poll_event *event);
void poll_wait(struct poll_table *table, struct poll_event *event);
int poll_table_wait(struct poll_table *table, struct timespec *timeout);

ssize_t syscall_ppoll(void *ctx, struct pollfd *fds, size_t nfds,
					  struct timespec *timeout, void *sigmask);

#endif
