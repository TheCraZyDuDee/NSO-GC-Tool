#include "ff.h"

#include <errno.h>
#include <string.h>

static void clear_runtime(struct gc_ff_effect *e)
{
    e->running = false;
    e->repeats = 0;
    e->start_ns = 0;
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
    if (!upload->old.type || !e->in_use)
        memset(e, 0, sizeof(*e));
    e->in_use = true;
    /* The single motor gives the high-frequency channel half weight. */
    const uint16_t strong = upload->effect.u.rumble.strong_magnitude;
    const uint16_t weak = upload->effect.u.rumble.weak_magnitude >> 1;
    e->magnitude = strong > weak ? strong : weak;
    e->delay_ms = upload->effect.replay.delay;
    e->duration_ms = upload->effect.replay.length;
    if (!e->magnitude)
        clear_runtime(e);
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

    if (value <= 0 || !e->magnitude)
        return;

    e->repeats = (uint32_t)value;
    e->start_ns = nso_nanoseconds(now);
}

bool gc_ff_tick(struct gc_ff_effect effects[GC_FF_MAX_EFFECTS],
                const struct timespec *now)
{
    bool any_active = false;
    const uint64_t now_ns = nso_nanoseconds(now);
    for (size_t i = 0; i < GC_FF_MAX_EFFECTS; ++i) {
        struct gc_ff_effect *e = &effects[i];
        if (!e->repeats)
            continue;

        /* Anchor repetitions to the play request. A late read can skip an
           entire pulse without replaying it or stretching the effect. */
        const uint64_t elapsed_ms = (now_ns - e->start_ns) / 1000000U;
        if (!e->duration_ms) {
            e->running = elapsed_ms >= e->delay_ms;
        } else {
            const uint32_t cycle_ms = e->delay_ms + e->duration_ms;
            if (elapsed_ms / cycle_ms >= e->repeats) {
                clear_runtime(e);
                continue;
            }
            e->running = elapsed_ms % cycle_ms >= e->delay_ms;
        }
        any_active |= e->running;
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
        if (e->magnitude > magnitude)
            magnitude = e->magnitude;
    }
    return magnitude;
}

enum nso_motor nso_rumble_step(struct nso_rumble *rumble, uint16_t magnitude, uint64_t now_ns)
{
    if (!magnitude) {
        if (!rumble->next_ns)
            return NSO_MOTOR_IDLE;
        *rumble = (struct nso_rumble){0};
        return NSO_MOTOR_STOP;
    }

    /* Both interrupt endpoints poll every 4 ms. Allow small variations in
       input completion time, and skip missed slots instead of sending bursts. */
    const uint64_t period = 4000000;
    const uint64_t tolerance = 500000;
    if (now_ns + tolerance < rumble->next_ns)
        return NSO_MOTOR_IDLE;
    if (!rumble->next_ns || now_ns >= rumble->next_ns + period)
        rumble->next_ns = now_ns;
    rumble->next_ns += period;

    /* First-order delta-sigma. The first nonzero sample starts the motor.
       Keep the residual across intensity changes, reset it on STOP. */
    if (rumble->error < magnitude) {
        rumble->error = (uint16_t)(rumble->error + (UINT16_MAX - magnitude));
        return NSO_MOTOR_ON;
    }
    rumble->error = (uint16_t)(rumble->error - magnitude);
    return NSO_MOTOR_OFF;
}

