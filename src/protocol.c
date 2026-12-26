#include "protocol.h"

#include <string.h>

static void unpack_pair(const uint8_t p[3], int *x, int *y)
{
    *x = p[0] | ((p[1] & 0x0f) << 8);
    *y = (p[1] >> 4) | (p[2] << 4);
}

void nso_calibration_defaults(struct nso_calibration *cal)
{
    for (size_t i = 0; i < NSO_STICK_AXES; ++i)
        cal->stick[i] = (struct nso_stick_axis){2048, 1600, 1600};
    cal->trigger_zero[0] = 32;
    cal->trigger_zero[1] = 32;
}

bool nso_stick_calibrate(struct nso_stick_axis axes[2], const uint8_t packed[9])
{
    int center[2], above[2], below[2];
    unpack_pair(packed, &center[0], &center[1]);
    unpack_pair(packed + 3, &above[0], &above[1]);
    unpack_pair(packed + 6, &below[0], &below[1]);
    for (size_t i = 0; i < 2; ++i) {
        if (center[i] < 256 || center[i] > 3839 || above[i] < 256 || below[i] < 256)
            return false;
    }
    for (size_t i = 0; i < 2; ++i)
        axes[i] = (struct nso_stick_axis){center[i], below[i], above[i]};
    return true;
}

bool nso_decode(const uint8_t *report, size_t size, struct nso_state *raw)
{
    if (size != NSO_REPORT_SIZE || report[0] != 0x05)
        return false;

    static const struct { uint8_t byte, mask; } buttons[NSO_BUTTON_COUNT] = {
        [NSO_A] = {5, 0x08}, [NSO_B] = {5, 0x04},
        [NSO_X] = {5, 0x02}, [NSO_Y] = {5, 0x01},
        [NSO_START] = {6, 0x02}, [NSO_SELECT] = {6, 0x41}, /* Minus or C. */
        [NSO_HOME] = {6, 0x10}, [NSO_CAPTURE] = {6, 0x20},
        [NSO_ZL] = {7, 0x80}, [NSO_Z] = {5, 0x80},
        [NSO_L_CLICK] = {7, 0x40}, [NSO_R_CLICK] = {5, 0x40},
    };

    raw->buttons = 0;
    for (size_t i = 0; i < NSO_BUTTON_COUNT; ++i) {
        if (report[buttons[i].byte] & buttons[i].mask)
            raw->buttons |= (uint16_t)(1U << i);
    }
    unpack_pair(report + 11, &raw->axes[NSO_LX], &raw->axes[NSO_LY]);
    unpack_pair(report + 14, &raw->axes[NSO_CX], &raw->axes[NSO_CY]);
    raw->axes[NSO_LT] = report[0x3d];
    raw->axes[NSO_RT] = report[0x3e];
    raw->axes[NSO_HAT_X] = !!(report[7] & 4) - !!(report[7] & 8);
    raw->axes[NSO_HAT_Y] = !!(report[7] & 1) - !!(report[7] & 2);
    return true;
}

static int clamp(int value, int min, int max)
{
    if (value < min)
        return min;
    return value > max ? max : value;
}

void nso_normalize(const struct nso_state *raw, const struct nso_calibration *cal,
                   struct nso_state *mapped)
{
    *mapped = *raw;
    for (size_t i = 0; i < NSO_STICK_AXES; ++i) {
        const struct nso_stick_axis *axis = &cal->stick[i];
        const int offset = raw->axes[i] - axis->center;
        const int span = offset < 0 ? axis->below : axis->above;
        const int oriented = (i == NSO_LY || i == NSO_CY) ? -offset : offset;
        /* Remove the innermost 2% of travel and retain the full output range. */
        const int deadzone = span / 50;
        const int distance = oriented < 0 ? -oriented : oriented;
        const int travel = clamp(distance - deadzone, 0, span - deadzone);
        const int limit = oriented < 0 ? -32768 : 32767;
        mapped->axes[i] = travel * limit / (span - deadzone);
    }

    /* Allow a few counts of movement at rest. The click is independent. */
    const int full_travel = 228;
    for (size_t i = 0; i < 2; ++i) {
        const int rest = cal->trigger_zero[i] + 6;
        mapped->axes[NSO_LT + i] = clamp((raw->axes[NSO_LT + i] - rest) *
                                        NSO_TRIGGER_MAX / (full_travel - rest),
                                        0, NSO_TRIGGER_MAX);
    }
}

void nso_rumble_report(uint8_t report[NSO_REPORT_SIZE], unsigned int sequence, enum nso_motor motor)
{
    memset(report, 0, NSO_REPORT_SIZE);
    report[0] = 0x03;
    report[1] = (uint8_t)(0x50 | (sequence & 0x0f));
    report[2] = (uint8_t)motor;
}
