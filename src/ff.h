#ifndef NSO_GC_FF_H
#define NSO_GC_FF_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include <linux/input.h>
#include <linux/uinput.h>

#define GC_FF_MAX_EFFECTS 16

struct gc_ff_effect {
    bool in_use;
    bool scheduled;
    bool running;
    uint16_t strong_magnitude;
    uint16_t weak_magnitude;
    uint32_t delay_ms;
    uint32_t duration_ms;
    int32_t cycles_left;
    struct timespec next_start;
    struct timespec end_time;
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
