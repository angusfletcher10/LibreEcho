#ifndef AUDIOD_RING_H
#define AUDIOD_RING_H

#include "listener.h"
#include <time.h>

/* Private Unix datagrams. Each is a full snapshot, never PCM. A lost
 * datagram cannot leave a track lit indefinitely. */
enum { RING_V1 = 0x52494e01, RING_END = -1, NO_WAKE = -1, NO_BEARING = -2 };
typedef struct {
    int64_t sent_ms;
    int32_t version, count, angle[SOURCES], wake, reserved;
} RingUpdate;
_Static_assert(sizeof(RingUpdate) == 40, "ring protocol layout");

static inline int64_t ring_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return (int64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
}
#endif
