#ifndef EVENT_H
#define EVENT_H

#include <locks/spinlock.h>
#include <sched/sched.h>
#include <sched/thread.h>

struct event {
	bool state;
	struct wait_queue waiters;
};

void event_trigger(struct event *ev);
void event_reset(struct event *ev);
void event_wait(struct event *ev);
bool event_test(struct event *ev);

#endif
