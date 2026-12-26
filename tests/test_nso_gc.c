#include "ff.h"
#include "protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static void test_input(void)
{
    static const struct { size_t byte; uint8_t mask; enum nso_button button; } buttons[] = {
        {5, 0x08, NSO_A}, {5, 0x04, NSO_B}, {5, 0x02, NSO_X}, {5, 0x01, NSO_Y},
        {6, 0x02, NSO_START}, {6, 0x01, NSO_SELECT}, {6, 0x40, NSO_SELECT},
        {6, 0x10, NSO_HOME}, {6, 0x20, NSO_CAPTURE},
        {7, 0x80, NSO_ZL}, {5, 0x80, NSO_Z}, {7, 0x40, NSO_L_CLICK}, {5, 0x40, NSO_R_CLICK},
    };
    uint8_t report[NSO_REPORT_SIZE] = {
        [0] = 0x05, [11] = 0xbc, [12] = 0x3a, [13] = 0x12,
        [14] = 0x61, [15] = 0xf4, [16] = 0xef, [0x3d] = 118, [0x3e] = 37,
    };
    struct nso_state state;
    CHECK(!nso_decode(report, sizeof(report) - 1, &state));
    report[0] = 0x0a;
    CHECK(!nso_decode(report, sizeof(report), &state));
    report[0] = 0x05;

    for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        report[buttons[i].byte] = buttons[i].mask;
        CHECK(nso_decode(report, sizeof(report), &state));
        CHECK(state.buttons == (1U << buttons[i].button));
        report[buttons[i].byte] = 0;
    }
    report[7] = 0x06;
    CHECK(nso_decode(report, sizeof(report), &state));
    CHECK(state.axes[NSO_LX] == 0xabc && state.axes[NSO_LY] == 0x123);
    CHECK(state.axes[NSO_CX] == 0x461 && state.axes[NSO_CY] == 0xeff);
    CHECK(state.axes[NSO_LT] == 118 && state.axes[NSO_RT] == 37);
    CHECK(state.axes[NSO_HAT_X] == 1 && state.axes[NSO_HAT_Y] == -1);
    CHECK(state.buttons == 0);
    report[7] = 0x09;
    CHECK(nso_decode(report, sizeof(report), &state));
    CHECK(state.axes[NSO_HAT_X] == -1 && state.axes[NSO_HAT_Y] == 1);
}

static void test_calibration(void)
{
    struct nso_calibration cal;
    nso_calibration_defaults(&cal);

    const uint8_t custom[9] = {0x00, 0x08, 0x80, 0x00, 0x36, 0x44, 0x00, 0x05, 0x50};
    CHECK(nso_stick_calibrate(cal.stick, custom));
    CHECK(cal.stick[0].center == 2048);
    CHECK(cal.stick[0].above == 1536);
    CHECK(cal.stick[1].above == 1091);
    CHECK(cal.stick[1].below == 1280);
    const uint8_t invalid[9] = {0};
    CHECK(!nso_stick_calibrate(cal.stick, invalid));
    CHECK(cal.stick[0].above == 1536);

    const struct nso_state raw = {
        .axes = {3584, 3139, 2048, 2016, 38, 229, 1, -1},
        .buttons = 1U << NSO_R_CLICK,
    };
    struct nso_state mapped;
    nso_normalize(&raw, &cal, &mapped);
    CHECK(mapped.axes[NSO_LX] == 32767 && mapped.axes[NSO_LY] == -32768);
    CHECK(mapped.axes[NSO_CX] == 0 && mapped.axes[NSO_CY] == 0);
    CHECK(mapped.axes[NSO_LT] == 0 && mapped.axes[NSO_RT] == NSO_TRIGGER_MAX);
    CHECK(mapped.axes[NSO_HAT_X] == 1 && mapped.axes[NSO_HAT_Y] == -1);
    CHECK(mapped.buttons == raw.buttons);

    struct nso_state half_pull = raw;
    half_pull.axes[NSO_LT] = 133;
    nso_normalize(&half_pull, &cal, &mapped);
    CHECK(mapped.axes[NSO_LT] == NSO_TRIGGER_MAX / 2);
    CHECK(!(mapped.buttons & (1U << NSO_L_CLICK)));
}

static void test_rumble(void)
{
    struct gc_ff_effect effects[GC_FF_MAX_EFFECTS] = {0};
    const struct uinput_ff_upload upload = {
        .effect = {.type = FF_RUMBLE, .id = 3, .replay = {.delay = 10, .length = 50},
                   .u.rumble.weak_magnitude = 25000},
    };
    CHECK(gc_ff_upload(effects, &upload) == 3);
    CHECK(!effects[0].in_use && effects[3].in_use);

    struct timespec time = {0, 0};
    gc_ff_start(effects, 3, 1, &time);
    CHECK(!gc_ff_tick(effects, &time));
    time.tv_nsec = 10000000;
    CHECK(gc_ff_tick(effects, &time));
    CHECK(gc_ff_rumble_magnitude(effects) == 12500);
    time.tv_nsec = 60000000;
    CHECK(!gc_ff_tick(effects, &time) && gc_ff_rumble_magnitude(effects) == 0);

    gc_ff_start(effects, 3, 1, &time);
    gc_ff_cancel_playback(effects);
    time.tv_nsec = 70000000;
    CHECK(!gc_ff_tick(effects, &time) && effects[3].in_use);

    gc_ff_start(effects, 3, 1, &time);
    time.tv_nsec = 80000000;
    CHECK(gc_ff_tick(effects, &time));
    gc_ff_cancel_playback(effects);
    CHECK(gc_ff_rumble_magnitude(effects) == 0 && effects[3].in_use);

    uint8_t report[NSO_REPORT_SIZE];
    const uint8_t motor_on[NSO_REPORT_SIZE] = {3, 0x5f, 1};
    const uint8_t motor_stop[NSO_REPORT_SIZE] = {3, 0x50, 2};
    nso_rumble_report(report, 15, NSO_MOTOR_ON);
    CHECK(memcmp(report, motor_on, sizeof(report)) == 0);
    nso_rumble_report(report, 16, NSO_MOTOR_STOP);
    CHECK(memcmp(report, motor_stop, sizeof(report)) == 0);
    nso_rumble_report(report, 17, NSO_MOTOR_OFF);
    CHECK(report[0] == 3 && report[1] == 0x51 && report[2] == 0);
}

static void test_modulation(void)
{
    const uint16_t levels[] = {1, 16384, 32768, 49152, UINT16_MAX};
    for (size_t i = 0; i < sizeof(levels) / sizeof(*levels); ++i) {
        struct nso_rumble motor = {0};
        uint64_t now = 0;
        unsigned int pulses = 0;
        for (unsigned int sample = 0; sample < UINT16_MAX; ++sample) {
            const enum nso_motor command = nso_rumble_step(&motor, levels[i], now);
            CHECK(command == NSO_MOTOR_ON || command == NSO_MOTOR_OFF);
            pulses += command == NSO_MOTOR_ON;
            CHECK(nso_rumble_step(&motor, levels[i], now + 1000000) == NSO_MOTOR_IDLE);
            now += 4000000;
        }
        CHECK(pulses == levels[i]);
        CHECK(nso_rumble_step(&motor, 0, now - 1000000) == NSO_MOTOR_STOP);
        CHECK(nso_rumble_step(&motor, 0, now) == NSO_MOTOR_IDLE);
        CHECK(nso_rumble_step(&motor, 1, now) == NSO_MOTOR_ON);
        CHECK(nso_rumble_step(&motor, UINT16_MAX, now + 4000000) == NSO_MOTOR_ON);
        CHECK(nso_rumble_step(&motor, UINT16_MAX, now + 40000000) == NSO_MOTOR_ON);
        CHECK(nso_rumble_step(&motor, UINT16_MAX, now + 40000000) == NSO_MOTOR_IDLE);
    }
}

static void test_overlap(void)
{
    struct gc_ff_effect effects[GC_FF_MAX_EFFECTS] = {0};
    struct uinput_ff_upload upload = {
        .effect = {.type = FF_RUMBLE, .id = 0, .replay.length = 20,
                   .u.rumble = {.strong_magnitude = 10000, .weak_magnitude = 40000}},
    };
    struct timespec now = {0};
    CHECK(gc_ff_upload(effects, &upload) == 0);
    gc_ff_start(effects, 0, 2, &now);
    upload.effect.id = 1;
    upload.effect.u.rumble.strong_magnitude = 50000;
    CHECK(gc_ff_upload(effects, &upload) == 1);
    gc_ff_start(effects, 1, 1, &now);
    CHECK(gc_ff_tick(effects, &now) && gc_ff_rumble_magnitude(effects) == 50000);
    gc_ff_start(effects, 1, 0, &now);
    CHECK(gc_ff_rumble_magnitude(effects) == 20000);
    now.tv_nsec = 20000000;
    CHECK(gc_ff_tick(effects, &now) && gc_ff_rumble_magnitude(effects) == 20000);
    upload.effect.id = 0;
    upload.old.type = FF_RUMBLE;
    upload.effect.u.rumble.strong_magnitude = UINT16_MAX;
    CHECK(gc_ff_upload(effects, &upload) == 0);
    CHECK(gc_ff_rumble_magnitude(effects) == UINT16_MAX);
    now.tv_nsec = 40000000;
    CHECK(!gc_ff_tick(effects, &now));
    gc_ff_start(effects, 0, 1, &now);
    CHECK(gc_ff_tick(effects, &now));
    gc_ff_erase(effects, 0);
    CHECK(gc_ff_rumble_magnitude(effects) == 0);

    upload.old.type = 0;
    upload.effect.replay.delay = 5;
    CHECK(gc_ff_upload(effects, &upload) == 0);
    gc_ff_start(effects, 0, 2, &now);
    now.tv_nsec = 66000000;
    CHECK(!gc_ff_tick(effects, &now));
    now.tv_nsec = 72000000;
    CHECK(gc_ff_tick(effects, &now));
    now.tv_nsec = 91000000;
    CHECK(!gc_ff_tick(effects, &now));
    gc_ff_start(effects, 0, 1, &now);
    now.tv_nsec = 120000000;
    CHECK(!gc_ff_tick(effects, &now));

    upload.effect.replay.delay = 0;
    upload.effect.replay.length = 0;
    CHECK(gc_ff_upload(effects, &upload) == 0);
    gc_ff_start(effects, 0, 1, &now);
    now.tv_sec = 10;
    CHECK(gc_ff_tick(effects, &now));
    upload.old.type = FF_RUMBLE;
    upload.effect.u.rumble.strong_magnitude = 0;
    upload.effect.u.rumble.weak_magnitude = 0;
    CHECK(gc_ff_upload(effects, &upload) == 0);
    CHECK(!gc_ff_tick(effects, &now) && gc_ff_rumble_magnitude(effects) == 0);
}

int main(void)
{
    test_input();
    test_calibration();
    test_rumble();
    test_modulation();
    test_overlap();
    return EXIT_SUCCESS;
}
