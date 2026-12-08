#ifndef ROTARY_EVENT_H
#define ROTARY_EVENT_H
#include <linux/types.h>

/* One record per read. Timestamp is CLOCK_MONOTONIC in nanoseconds. */
enum rotary_action { ROTARY_CCW = -1, ROTARY_CW = 1, ROTARY_CLICK = 2 };
struct rotary_event {
	__aligned_u64 timestamp_ns;
	__s32 action;
	__u32 reserved;
};
#endif
