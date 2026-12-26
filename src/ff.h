#ifndef NSO_GC_FF_H
#define NSO_GC_FF_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include <linux/input.h>
#include <linux/uinput.h>

#include "protocol.h"

static inline uint64_t nso_nanoseconds(const struct timespec *time)
{
    return (uint64_t)time->tv_sec * 1000000000U + (uint64_t)time->tv_nsec;
}

struct nso_rumble {
    uint16_t error;
    uint64_t next_ns;
};

enum nso_motor nso_rumble_step(struct nso_rumble *rumble, uint16_t magnitude, uint64_t now_ns);

#define GC_FF_MAX_EFFECTS 16

struct gc_ff_effect {
    bool in_use;
    bool running;
    uint16_t magnitude;
    uint32_t delay_ms;
    uint32_t duration_ms;
    uint32_t repeats;
    uint64_t start_ns;
};

void gc_ff_cancel_playback(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS]);
int gc_ff_upload(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS],
                 const struct uinput_ff_upload *upload);
void gc_ff_erase(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS], unsigned int id);
void gc_ff_start(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS], unsigned int id,
                 int value, const struct timespec *now);
bool gc_ff_tick(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS],
                const struct timespec *now);
uint16_t gc_ff_rumble_magnitude(const struct gc_ff_effect effects[GC_FF_MAX_EFFECTS]);

#endif
