#ifndef EVENT_H
#define EVENT_H

#include <locks/spinlock.h>
#include <sched/sched.h>
#include <sched/thread.h>

struct event {
	bool state;
	struct wait_queue waiters;
};

struct event_many {
	struct spinlock lock;

	bool state;
	llist_t waiters;
};

enum event_many_coord_state {
	EVENT_COORD_ARMING,
	EVENT_COORD_SLEEPING,
	EVENT_COORD_TRIGGERED,
};

struct event_many_coord {
	struct spinlock lock;
	struct thread *thrd;
	enum event_many_coord_state state;
	int triggered_index;
};

struct event_many_node {
	struct event_many_coord *coord;
	int index;
	bool off_the_list;

	llist_node_t w_links;
};

void event_trigger(struct event *ev);
void event_reset(struct event *ev);
void event_wait(struct event *ev);
bool event_test(struct event *ev);

void event_reset_many(struct event_many *em);
int event_wait_on_many(struct event_many **em, size_t count);
bool event_test_many(struct event_many *em);
void event_trigger_many(struct event_many *em);

#endif
