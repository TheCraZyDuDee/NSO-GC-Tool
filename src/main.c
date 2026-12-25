#include "bridge.h"
#include "uinput_backend.h"
#include "usb.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

enum run_mode { BRIDGE, MONITOR, RUMBLE_TEST };

static volatile sig_atomic_t stopping;

static void stop(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static void show_state(const struct nso_state *raw, const struct nso_state *state)
{
    printf("Stick %6d %6d  C-stick %6d %6d  L %4d  R %4d  D-pad %+d %+d  [",
           state->axes[NSO_LX], state->axes[NSO_LY], state->axes[NSO_CX], state->axes[NSO_CY],
           state->axes[NSO_LT], state->axes[NSO_RT],
           state->axes[NSO_HAT_X], state->axes[NSO_HAT_Y]);
    for (size_t i = 0; i < NSO_BUTTON_COUNT; ++i) {
        if (state->buttons & (1U << i))
            printf(" %s", nso_button_names[i]);
    }
    printf(" ]  Raw %d %d %d %d %d %d\n",
           raw->axes[NSO_LX], raw->axes[NSO_LY], raw->axes[NSO_CX], raw->axes[NSO_CY],
           raw->axes[NSO_LT], raw->axes[NSO_RT]);
}

static bool monitor_changed(const struct nso_state *previous, const struct nso_state *current)
{
    if (previous->buttons != current->buttons)
        return true;
    for (size_t i = 0; i < NSO_AXIS_COUNT; ++i) {
        const int threshold = i < NSO_STICK_AXES ? 128 : 1;
        const int delta = current->axes[i] - previous->axes[i];
        if (delta >= threshold || delta <= -threshold)
            return true;
    }
    return false;
}

static int check_rumble(struct nso_usb *usb)
{
    fprintf(stderr, "Sending a one-second rumble test\n");
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const uint64_t end = nso_milliseconds(now) + 1000;
    while (!stopping && nso_milliseconds(now) < end) {
        const int rc = nso_usb_rumble(usb, true);
        if (rc < 0) {
            fprintf(stderr, "Rumble output: %s\n", libusb_error_name(rc));
            return 1;
        }
        const struct timespec interval = {.tv_nsec = 12000000};
        nanosleep(&interval, NULL);
        clock_gettime(CLOCK_MONOTONIC, &now);
    }
    const int rc = nso_usb_rumble(usb, false);
    if (rc < 0) {
        fprintf(stderr, "Rumble stop: %s\n", libusb_error_name(rc));
        return 1;
    }
    return 0;
}

static int monitor_input(struct nso_usb *usb, const struct nso_calibration *cal)
{
    bool seen_report = false;
    struct nso_state last_displayed = {0};
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t last_input = nso_milliseconds(now);

    while (!stopping) {
        uint8_t report[NSO_REPORT_SIZE];
        const int length = nso_usb_read(usb, report);
        if (length == LIBUSB_ERROR_NO_DEVICE) {
            fputs("Controller disconnected\n", stderr);
            return 1;
        }
        if (length < 0 && length != LIBUSB_ERROR_TIMEOUT && length != LIBUSB_ERROR_INTERRUPTED) {
            fprintf(stderr, "Reading controller: %s\n", libusb_error_name(length));
            return 1;
        }

        clock_gettime(CLOCK_MONOTONIC, &now);
        const uint64_t ms = nso_milliseconds(now);
        struct nso_state raw;
        if (length > 0 && nso_decode(report, (size_t)length, &raw)) {
            struct nso_state state;
            nso_normalize(&raw, cal, &state);
            if (!seen_report || monitor_changed(&last_displayed, &state)) {
                show_state(&raw, &state);
                last_displayed = state;
            }
            seen_report = true;
            last_input = ms;
        }

        if (ms - last_input > 2000) {
            fputs("No valid controller reports for two seconds\n", stderr);
            return 1;
        }
    }
    return 0;
}

static void release_usb(struct nso_usb *usb)
{
    if (usb->rumble_sequence)
        nso_usb_rumble(usb, false);
    nso_usb_close(usb);
}

static int connect_usb(libusb_context *context, struct nso_usb *usb, struct nso_calibration *cal)
{
    const int rc = nso_usb_open(context, usb);
    if (rc < 0)
        return rc;
    return nso_usb_initialize(usb, cal);
}

static void report_usb_error(int result)
{
    fprintf(stderr, "Connecting to NSO GameCube Controller (057e:2073): %s\n",
            libusb_error_name(result));
    if (result == LIBUSB_ERROR_NO_DEVICE)
        fputs("Connect the controller with a USB data cable.\n", stderr);
    else if (result == LIBUSB_ERROR_ACCESS)
        fputs("Check the installed udev rules and your device permissions.\n", stderr);
    else if (result == LIBUSB_ERROR_BUSY)
        fputs("Close any app using the physical controller.\n", stderr);
}

static int check_device_access(void)
{
    const int uinput = nso_pad_check_access();
    if (uinput == 0) {
        puts("uinput access: OK");
    } else {
        fprintf(stderr, "uinput access: %s\n", strerror(-uinput));
        if (uinput == -ENOENT || uinput == -ENODEV)
            fputs("Load the uinput module, then check again.\n", stderr);
        else if (uinput == -EACCES || uinput == -EPERM)
            fputs("See the uinput permission setup in the README.\n", stderr);
    }

    libusb_context *context;
    int usb = libusb_init(&context);
    if (usb < 0) {
        fprintf(stderr, "Controller USB access could not be checked: %s\n", libusb_error_name(usb));
        return 1;
    }
    usb = nso_usb_check_access(context);
    libusb_exit(context);

    if (usb == 0) {
        puts("Controller USB access: OK for connected controllers (057e:2073)");
    } else if (usb == LIBUSB_ERROR_NO_DEVICE) {
        puts("Controller USB access: controller unplugged. Connect it and rerun nso-gc --check-access.");
    } else {
        fprintf(stderr, "Controller USB access: %s\n", libusb_error_name(usb));
        if (usb == LIBUSB_ERROR_ACCESS)
            fputs("See the controller USB permission setup in the README.\n", stderr);
    }
    if (uinput == 0 && usb == 0) {
        puts("Device access is ready. No additional udev rules are needed.");
        return 0;
    }
    return 1;
}

static void usage(FILE *stream)
{
    fputs("Usage: nso-gc [--monitor | --rumble-test | --check-access | --version | --help]\n"
          "  Default        Bridge up to four USB controllers and reconnect automatically\n"
          "  --monitor     Print analog values and button changes without a virtual pad\n"
          "  --rumble-test Run a one-second native motor test\n"
          "  --check-access Check USB and uinput access without claiming devices\n"
          "  --version      Show the installed version\n"
          "  --help        Show this help\n", stream);
}

int main(int argc, char **argv)
{
    enum run_mode mode = BRIDGE;
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        usage(stdout);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("nso-gc " NSO_GC_VERSION);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--check-access") == 0)
        return check_device_access();
    if (argc == 2 && strcmp(argv[1], "--monitor") == 0)
        mode = MONITOR;
    else if (argc == 2 && strcmp(argv[1], "--rumble-test") == 0)
        mode = RUMBLE_TEST;
    else if (argc != 1) {
        usage(stderr);
        return 2;
    }

    const struct sigaction action = {.sa_handler = stop};
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    setvbuf(stdout, NULL, _IOLBF, 0);

    libusb_context *context;
    int rc = libusb_init(&context);
    if (rc < 0) {
        fprintf(stderr, "Initializing USB: %s\n", libusb_error_name(rc));
        return 1;
    }

    int result = 1;
    if (mode == BRIDGE) {
        result = nso_run_bridge(context, &stopping);
        goto done;
    }

    struct nso_usb usb = {0};
    struct nso_calibration calibration;
    rc = connect_usb(context, &usb, &calibration);
    if (rc < 0) {
        report_usb_error(rc);
    } else if (mode == RUMBLE_TEST) {
        result = check_rumble(&usb);
    } else {
        puts("Monitoring NSO GameCube Controller over USB. Press Ctrl+C to stop.");
        result = monitor_input(&usb, &calibration);
    }
    release_usb(&usb);
done:
    libusb_exit(context);
    return result;
}
