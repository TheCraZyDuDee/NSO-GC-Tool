#ifndef NSO_GC_PROTOCOL_H
#define NSO_GC_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { NSO_VENDOR = 0x057e, NSO_PRODUCT = 0x2073, NSO_REPORT_SIZE = 64 };
enum nso_button {
    NSO_A, NSO_B, NSO_X, NSO_Y, NSO_START, NSO_SELECT, NSO_HOME, NSO_CAPTURE,
    NSO_ZL, NSO_Z, NSO_L_CLICK, NSO_R_CLICK, NSO_BUTTON_COUNT
};
enum nso_axis {
    NSO_LX, NSO_LY, NSO_CX, NSO_CY, NSO_LT, NSO_RT, NSO_HAT_X, NSO_HAT_Y,
    NSO_AXIS_COUNT
};
enum { NSO_STICK_AXES = 4, NSO_TRIGGER_MAX = 4095 };

struct nso_state {
    uint16_t buttons;
    int axes[NSO_AXIS_COUNT];
};

struct nso_stick_axis {
    int center;
    int below;
    int above;
};

struct nso_calibration {
    struct nso_stick_axis stick[NSO_STICK_AXES];
    uint8_t trigger_zero[2];
};

void nso_calibration_defaults(struct nso_calibration *cal);
bool nso_stick_calibrate(struct nso_stick_axis axes[2], const uint8_t packed[9]);
bool nso_decode(const uint8_t *report, size_t size, struct nso_state *raw);
void nso_normalize(const struct nso_state *raw, const struct nso_calibration *cal,
                   struct nso_state *mapped);
enum nso_motor { NSO_MOTOR_OFF = 0, NSO_MOTOR_ON = 1, NSO_MOTOR_STOP = 2, NSO_MOTOR_IDLE };
void nso_rumble_report(uint8_t report[NSO_REPORT_SIZE], unsigned int sequence, enum nso_motor motor);

#endif
