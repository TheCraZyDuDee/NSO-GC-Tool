#include "uinput_backend.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const uint16_t button_codes[NSO_BUTTON_COUNT] = {
    [NSO_A] = BTN_SOUTH, [NSO_B] = BTN_EAST, [NSO_X] = BTN_NORTH, [NSO_Y] = BTN_WEST,
    [NSO_START] = BTN_START, [NSO_SELECT] = BTN_SELECT,
    [NSO_HOME] = BTN_MODE, [NSO_CAPTURE] = KEY_RECORD,
    [NSO_ZL] = BTN_TL, [NSO_Z] = BTN_TR, [NSO_L_CLICK] = BTN_TL2, [NSO_R_CLICK] = BTN_TR2,
};

const char *const nso_button_names[NSO_BUTTON_COUNT] = {
    "A", "B", "X", "Y", "Start", "Select", "Home", "Capture",
    "ZL", "Z", "L-click", "R-click",
};

static const uint16_t axis_codes[NSO_AXIS_COUNT] = {
    ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y,
};

static int setup_pad(int fd, unsigned int player)
{
    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_ABS) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_FF) < 0 ||
        ioctl(fd, UI_SET_FFBIT, FF_RUMBLE) < 0)
        return -errno;

    for (size_t i = 0; i < NSO_BUTTON_COUNT; ++i) {
        if (ioctl(fd, UI_SET_KEYBIT, button_codes[i]) < 0)
            return -errno;
    }
    for (size_t i = 0; i < NSO_AXIS_COUNT; ++i) {
        struct uinput_abs_setup axis = {.code = axis_codes[i]};
        if (i < NSO_STICK_AXES) {
            axis.absinfo.minimum = -32768;
            axis.absinfo.maximum = 32767;
            axis.absinfo.flat = 1024;
        } else if (i < NSO_HAT_X) {
            axis.absinfo.maximum = NSO_TRIGGER_MAX;
        } else {
            axis.absinfo.minimum = -1;
            axis.absinfo.maximum = 1;
        }
        if (ioctl(fd, UI_ABS_SETUP, &axis) < 0)
            return -errno;
    }

    struct uinput_setup setup = {
        .id = { .bustype = BUS_VIRTUAL, .vendor = NSO_VENDOR, .product = NSO_PRODUCT,
                .version = 1 },
        .name = "NSO GameCube Controller (nso-gc)",
        .ff_effects_max = GC_FF_MAX_EFFECTS,
    };
    if (player > 1)
        snprintf(setup.name, sizeof(setup.name), "NSO GameCube Controller (nso-gc) Player %u",
                 player);
    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0)
        return -errno;
    return 0;
}

static int open_uinput(void)
{
    const int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}

int nso_pad_check_access(void)
{
    const int fd = open_uinput();
    if (fd < 0)
        return fd;
    close(fd);
    return 0;
}

int nso_pad_open(struct nso_pad *pad, unsigned int player)
{
    *pad = (struct nso_pad){.fd = -1};
    const int fd = open_uinput();
    if (fd < 0)
        return fd;

    const int rc = setup_pad(fd, player);
    if (rc < 0) {
        close(fd);
        return rc;
    }

    pad->fd = fd;
    return 0;
}

int nso_pad_write(struct nso_pad *pad, const struct nso_state *state)
{
    struct input_event events[(size_t)NSO_BUTTON_COUNT + NSO_AXIS_COUNT + 1];
    size_t count = 0;
    const uint16_t changed = (uint16_t)(state->buttons ^ pad->previous.buttons);
    for (size_t i = 0; i < NSO_BUTTON_COUNT; ++i) {
        if (changed & (1U << i))
            events[count++] = (struct input_event) {
                .type = EV_KEY, .code = button_codes[i], .value = !!(state->buttons & (1U << i)),
            };
    }
    for (size_t i = 0; i < NSO_AXIS_COUNT; ++i) {
        if (state->axes[i] != pad->previous.axes[i])
            events[count++] = (struct input_event) {
                .type = EV_ABS, .code = axis_codes[i], .value = state->axes[i],
            };
    }
    if (count == 0)
        return 0;

    events[count++] = (struct input_event){.type = EV_SYN, .code = SYN_REPORT};
    ssize_t written;
    do {
        written = write(pad->fd, events, count * sizeof(*events));
    } while (written < 0 && errno == EINTR);

    if (written < 0)
        return -errno;
    if ((size_t)written != count * sizeof(*events))
        return -EIO;
    pad->previous = *state;
    return 0;
}

static int ff_request_ioctl(int fd, unsigned long request, void *data)
{
    int rc;
    do {
        rc = ioctl(fd, request, data);
    } while (rc < 0 && errno == EINTR);
    /* The kernel can expire a queued request before the bridge handles it. */
    return rc < 0 ? -errno : 0;
}

static int upload_effect(struct nso_pad *pad, uint32_t request_id)
{
    struct uinput_ff_upload upload = {.request_id = request_id};
    const int begin = ff_request_ioctl(pad->fd, UI_BEGIN_FF_UPLOAD, &upload);
    if (begin < 0)
        return begin == -EINVAL ? 0 : begin;
    const int rc = gc_ff_upload(pad->effects, &upload);
    upload.retval = rc < 0 ? rc : 0;
    const int end = ff_request_ioctl(pad->fd, UI_END_FF_UPLOAD, &upload);
    return end == -EINVAL ? 0 : end;
}

static int erase_effect(struct nso_pad *pad, uint32_t request_id)
{
    struct uinput_ff_erase erase = {.request_id = request_id};
    const int begin = ff_request_ioctl(pad->fd, UI_BEGIN_FF_ERASE, &erase);
    if (begin < 0)
        return begin == -EINVAL ? 0 : begin;
    if (erase.effect_id < GC_FF_MAX_EFFECTS)
        gc_ff_erase(pad->effects, erase.effect_id);
    else
        erase.retval = -EINVAL;
    const int end = ff_request_ioctl(pad->fd, UI_END_FF_ERASE, &erase);
    return end == -EINVAL ? 0 : end;
}

static int process_ff_event(struct nso_pad *pad, const struct timespec *now)
{
    struct input_event event;
    const ssize_t count = read(pad->fd, &event, sizeof(event));
    if (count < 0)
        return errno == EAGAIN || errno == EINTR ? 0 : -errno;
    if (count != (ssize_t)sizeof(event))
        return -EIO;

    int rc = 0;
    if (event.type == EV_UINPUT && event.code == UI_FF_UPLOAD)
        rc = upload_effect(pad, (uint32_t)event.value);
    else if (event.type == EV_UINPUT && event.code == UI_FF_ERASE)
        rc = erase_effect(pad, (uint32_t)event.value);
    else if (now && event.type == EV_FF && event.code < GC_FF_MAX_EFFECTS)
        gc_ff_start(pad->effects, event.code, event.value, now);
    return rc < 0 ? rc : 1;
}

int nso_pad_service_ff(struct nso_pad *pad, const struct timespec *now)
{
    /* Apply queued starts and stops together, with a bound on work per read. */
    for (unsigned int i = 0; i < GC_FF_MAX_EFFECTS; ++i) {
        const int rc = process_ff_event(pad, now);
        if (rc < 0)
            return rc;
        if (!rc)
            break;
    }

    if (now)
        gc_ff_tick(pad->effects, now);
    return 0;
}

void nso_pad_close(struct nso_pad *pad)
{
    if (pad->fd >= 0) {
        ioctl(pad->fd, UI_DEV_DESTROY);
        close(pad->fd);
        pad->fd = -1;
    }
}
