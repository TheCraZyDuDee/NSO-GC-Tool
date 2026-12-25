#include "ff.h"

#include <errno.h>
#include <string.h>

static struct timespec ts_add_ms(const struct timespec *in, uint32_t ms)
{
    struct timespec out = *in;
    out.tv_sec += (time_t)(ms / 1000U);
    out.tv_nsec += (long)((ms % 1000U) * 1000000UL);
    if (out.tv_nsec >= 1000000000L) {
        out.tv_sec++;
        out.tv_nsec -= 1000000000L;
    }
    return out;
}

static int ts_cmp(const struct timespec *a, const struct timespec *b)
{
    if (a->tv_sec < b->tv_sec) return -1;
    if (a->tv_sec > b->tv_sec) return 1;
    if (a->tv_nsec < b->tv_nsec) return -1;
    if (a->tv_nsec > b->tv_nsec) return 1;
    return 0;
}

static void clear_runtime(struct gc_ff_effect *e)
{
    e->scheduled = false;
    e->running = false;
    e->cycles_left = 0;
    e->next_start = (struct timespec){0, 0};
    e->end_time = (struct timespec){0, 0};
}

void gc_ff_cancel_playback(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS])
{
    for (size_t i = 0; i < GC_FF_MAX_EFFECTS; ++i)
        clear_runtime(&effects[i]);
}

int gc_ff_upload(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS],
                 const struct uinput_ff_upload *upload)
{
    if (!upload)
        return -EINVAL;
    if (upload->effect.type != FF_RUMBLE)
        return -EOPNOTSUPP;

    /* The kernel assigns the effect ID before requesting the upload. */
    const int id = upload->effect.id;
    if (id < 0 || id >= GC_FF_MAX_EFFECTS)
        return -EINVAL;

    struct gc_ff_effect *e = &effects[id];
    memset(e, 0, sizeof(*e));
    e->in_use = true;
    e->strong_magnitude = upload->effect.u.rumble.strong_magnitude;
    e->weak_magnitude = upload->effect.u.rumble.weak_magnitude;
    e->delay_ms = upload->effect.replay.delay;
    e->duration_ms = upload->effect.replay.length;
    return id;
}

void gc_ff_erase(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS], unsigned int id)
{
    if (id >= GC_FF_MAX_EFFECTS)
        return;
    memset(&effects[id], 0, sizeof(effects[id]));
}

void gc_ff_start(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS], unsigned int id,
                 int value, const struct timespec *now)
{
    if (id >= GC_FF_MAX_EFFECTS || !effects[id].in_use || !now)
        return;

    struct gc_ff_effect *e = &effects[id];
    clear_runtime(e);

    if (value <= 0 || (e->strong_magnitude == 0 && e->weak_magnitude == 0))
        return;

    e->cycles_left = value - 1;
    e->next_start = ts_add_ms(now, e->delay_ms);
    e->scheduled = true;
}

bool gc_ff_tick(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS],
                const struct timespec *now)
{
    bool any_active = false;

    for (int i = 0; i < GC_FF_MAX_EFFECTS; ++i) {
        struct gc_ff_effect *e = &effects[i];
        if (!e->in_use)
            continue;

        if (e->scheduled && ts_cmp(now, &e->next_start) >= 0) {
            e->scheduled = false;
            e->running = true;
            e->end_time = ts_add_ms(now, e->duration_ms);
        }

        if (e->running) {
            if (e->duration_ms == 0 || ts_cmp(now, &e->end_time) < 0) {
                any_active = true;
            } else if (e->cycles_left > 0) {
                e->cycles_left--;
                e->running = false;
                e->next_start = ts_add_ms(now, e->delay_ms);
                e->scheduled = true;
            } else {
                e->running = false;
            }
        }
    }

    return any_active;
}

/* Use the strongest channel across all active effects. */
uint16_t gc_ff_rumble_magnitude(const struct gc_ff_effect effects[GC_FF_MAX_EFFECTS])
{
    uint16_t magnitude = 0;
    if (!effects)
        return 0;

    for (int i = 0; i < GC_FF_MAX_EFFECTS; ++i) {
        const struct gc_ff_effect *e = &effects[i];
        if (!e->in_use || !e->running)
            continue;
        const uint16_t candidate = e->strong_magnitude > e->weak_magnitude
                                       ? e->strong_magnitude : e->weak_magnitude;
        if (candidate > magnitude)
            magnitude = candidate;
    }
    return magnitude;
}

