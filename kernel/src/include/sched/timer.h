#ifndef TIMER_H
#define TIMER_H

#include <sched/sched.h>
#include <time.h>

struct timer {
	uint64_t expiry;
	bool is_callback;
	union {
		struct {
			void (*callback)(struct timer *, void *ctx);
			void *ctx;
		};
		struct {
			struct thread *sleeping_thread;
			void *reserved;
		};
	};
	llist_node_t p_links;
};

extern uint64_t time_at_boot;

#define ONE_SECOND_IN_NS 1000000000

static inline uint64_t timer_timespec_to_time(struct timespec *ts) {
	return ts->tv_nsec + ts->tv_sec * ONE_SECOND_IN_NS;
}

static inline void timer_time_to_timespec(uint64_t time, struct timespec *ts) {
	ts->tv_sec = time / ONE_SECOND_IN_NS;
	ts->tv_nsec = time % ONE_SECOND_IN_NS;
}

void timer_process_queue(void);

int timer_register_callback(struct timespec *expiry_time,
							void (*callback)(struct timer *, void *ctx),
							void *ctx, struct timer **out_timer);
int timer_sleep(struct timespec *expiry_time);
void timer_cancel(struct timer *t);

uint64_t timer_get_ns(void);

int syscall_sleep(void *ctx, struct timespec *request,
				  struct timespec *remaining);
int syscall_get_time(void *ctx, int clock, struct timespec *ts);

#endif
