#include "bridge.h"
#include "uinput_backend.h"
#include "usb.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { PLAYER_SLOTS = 4, SCAN_INTERVAL_MS = 250, IDLE_INTERVAL_MS = 50 };

struct bridge {
    pthread_mutex_t lock; /* Protects the device references handed to workers. */
    atomic_bool stopping;
};

struct player_slot {
    struct bridge *bridge;
    pthread_t thread;
    unsigned int player;
    bool bound; /* This and location are only accessed by the scan thread. */
    struct nso_usb_location location;
    libusb_device *device; /* Owned by the slot until the worker finishes with it. */
    struct nso_pad pad;
};

static void pad_error(struct player_slot *slot, const char *action, int error)
{
    fprintf(stderr, "Player %u: %s: %s\n", slot->player, action, strerror(-error));
    atomic_store(&slot->bridge->stopping, true);
}

static void usb_error(unsigned int player, const char *action, int error)
{
    if (error == LIBUSB_ERROR_NO_DEVICE) {
        fprintf(stderr, "Player %u: controller disconnected\n", player);
    } else {
        const char *detail = "";
        if (error == LIBUSB_ERROR_BUSY)
            detail = ". Close the app using this controller to let the bridge retry";
        else if (error == LIBUSB_ERROR_ACCESS)
            detail = ". Run nso-gc --check-access to check permissions";
        fprintf(stderr, "Player %u: %s: %s%s\n", player, action, libusb_error_name(error),
                detail);
    }
}

static void play(struct player_slot *slot, struct nso_usb *usb,
                 const struct nso_calibration *calibration, bool *leds_set)
{
    bool rumbling = false;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t last_input = nso_milliseconds(now);
    uint64_t next_rumble = 0;
    /* Some pads briefly time out LED commands immediately after USB startup. */
    const uint64_t led_ready = last_input + 100;
    bool led_requested = false;

    while (!atomic_load(&slot->bridge->stopping)) {
        uint8_t report[NSO_REPORT_SIZE];
        const int length = nso_usb_read(usb, report);
        if (length < 0 && length != LIBUSB_ERROR_TIMEOUT && length != LIBUSB_ERROR_INTERRUPTED) {
            usb_error(slot->player, "Reading controller", length);
            return;
        }

        clock_gettime(CLOCK_MONOTONIC, &now);
        const uint64_t ms = nso_milliseconds(now);
        struct nso_state raw;
        if (length > 0 && nso_decode(report, (size_t)length, &raw)) {
            struct nso_state state;
            nso_normalize(&raw, calibration, &state);
            const int rc = nso_pad_write(&slot->pad, &state);
            if (rc < 0) {
                pad_error(slot, "Writing virtual gamepad", rc);
                return;
            }
            last_input = ms;
            if (!led_requested && ms >= led_ready) {
                led_requested = true;
                const int rc_led = nso_usb_set_player_leds(usb, slot->player);
                *leds_set = rc_led == 0;
                if (rc_led < 0 && rc_led != LIBUSB_ERROR_NO_DEVICE)
                    usb_error(slot->player, "Setting player LEDs", rc_led);
            }
        }

        if (ms - last_input > 2000) {
            fprintf(stderr, "Player %u: no valid controller reports for two seconds\n",
                    slot->player);
            return;
        }
        const int ff = nso_pad_service_ff(&slot->pad, &now);
        if (ff < 0) {
            pad_error(slot, "Reading force feedback", ff);
            return;
        }

        const bool active = gc_ff_rumble_magnitude(slot->pad.effects) != 0;
        if (active != rumbling || (active && ms >= next_rumble)) {
            const int rc = nso_usb_rumble(usb, active);
            if (rc < 0) {
                usb_error(slot->player, "Writing rumble", rc);
                return;
            }
            rumbling = active;
            next_rumble = ms + 12;
        }
    }
}

static void idle(struct player_slot *slot)
{
    struct pollfd event = {.fd = slot->pad.fd, .events = POLLIN};
    const int ready = poll(&event, 1, IDLE_INTERVAL_MS);
    if (ready > 0) {
        if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            pad_error(slot, "Waiting on virtual gamepad", -EIO);
            return;
        }
        const int rc = nso_pad_service_ff(&slot->pad, NULL);
        if (rc < 0)
            pad_error(slot, "Servicing force feedback while disconnected", rc);
    } else if (ready < 0 && errno != EINTR) {
        pad_error(slot, "Waiting for a controller", -errno);
    }
}

static int connect_and_play(struct player_slot *slot, libusb_device *device)
{
    struct nso_usb usb = {0};
    struct nso_calibration calibration;
    int rc = nso_usb_open_device(device, &usb);
    if (rc == 0)
        rc = nso_usb_initialize(&usb, &calibration);
    if (rc < 0 || atomic_load(&slot->bridge->stopping)) {
        nso_usb_close(&usb);
        return rc;
    }

    const bool reconnect = slot->pad.fd >= 0;
    if (!reconnect) {
        const int error = nso_pad_open(&slot->pad, slot->player);
        if (error < 0) {
            pad_error(slot, "Creating virtual gamepad via /dev/uinput", error);
            nso_usb_close(&usb);
            return 0;
        }
    }

    printf("Player %u: NSO GameCube Controller %s.\n",
           slot->player, reconnect ? "reconnected" : "ready");
    bool leds_set = false;
    play(slot, &usb, &calibration, &leds_set);

    if (usb.rumble_sequence)
        nso_usb_rumble(&usb, false);
    /* Clear the LEDs when releasing a live controller on shutdown. */
    if (leds_set && atomic_load(&slot->bridge->stopping))
        nso_usb_set_player_leds(&usb, 0);
    nso_usb_close(&usb);

    const struct nso_state neutral = {0};
    const int write_result = nso_pad_write(&slot->pad, &neutral);
    gc_ff_cancel_playback(slot->pad.effects);
    if (write_result < 0 && !atomic_load(&slot->bridge->stopping))
        pad_error(slot, "Releasing virtual gamepad inputs", write_result);
    return 0;
}

static void *run_slot(void *argument)
{
    struct player_slot *slot = argument;
    struct bridge *bridge = slot->bridge;
    int last_error = 0;
    while (!atomic_load(&bridge->stopping)) {
        pthread_mutex_lock(&bridge->lock);
        libusb_device *device = slot->device;
        pthread_mutex_unlock(&bridge->lock);

        if (!device) {
            idle(slot);
            continue;
        }

        const int rc = connect_and_play(slot, device);
        if (rc < 0 && rc != last_error)
            usb_error(slot->player, "Connecting to controller", rc);
        last_error = rc;

        pthread_mutex_lock(&bridge->lock);
        slot->device = NULL;
        pthread_mutex_unlock(&bridge->lock);
        libusb_unref_device(device);
    }

    nso_pad_close(&slot->pad);
    return NULL;
}

static int find_binding(const struct player_slot slots[PLAYER_SLOTS],
                        const struct nso_usb_location *location)
{
    for (int i = 0; i < PLAYER_SLOTS; ++i) {
        if (slots[i].bound && memcmp(&slots[i].location, location, sizeof(*location)) == 0)
            return i;
    }
    return -1;
}

static int available_slot(const struct player_slot slots[PLAYER_SLOTS],
                          const bool present[PLAYER_SLOTS])
{
    int fallback = -1;
    for (int i = 0; i < PLAYER_SLOTS; ++i) {
        if (!slots[i].bound)
            return i;
        if (fallback < 0 && !present[i] && !slots[i].device)
            fallback = i;
    }
    return fallback;
}

static void assign_controllers(struct player_slot slots[PLAYER_SLOTS],
                               libusb_device **devices, ssize_t count)
{
    bool present[PLAYER_SLOTS] = {false};
    /* Give returning USB ports first choice of their original slot. */
    for (ssize_t i = 0; i < count; ++i) {
        if (!nso_usb_is_controller(devices[i]))
            continue;
        const struct nso_usb_location location = nso_usb_location(devices[i]);
        const int slot = find_binding(slots, &location);
        if (slot < 0)
            continue;
        present[slot] = true;
        if (!slots[slot].device)
            slots[slot].device = libusb_ref_device(devices[i]);
    }

    for (ssize_t i = 0; i < count; ++i) {
        if (!nso_usb_is_controller(devices[i]))
            continue;
        const struct nso_usb_location location = nso_usb_location(devices[i]);
        if (find_binding(slots, &location) >= 0)
            continue;
        const int slot = available_slot(slots, present);
        if (slot < 0)
            break;

        slots[slot].bound = true;
        slots[slot].location = location;
        slots[slot].device = libusb_ref_device(devices[i]);
        present[slot] = true;
    }
}

int nso_run_bridge(libusb_context *context, const volatile sig_atomic_t *stop_requested)
{
    struct bridge bridge = {.lock = PTHREAD_MUTEX_INITIALIZER, .stopping = false};
    struct player_slot slots[PLAYER_SLOTS] = {0};

    /* Keep termination signals on the main thread. Workers use the atomic flag. */
    sigset_t signals, previous_mask;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    const int mask_error = pthread_sigmask(SIG_BLOCK, &signals, &previous_mask);
    if (mask_error) {
        fprintf(stderr, "Preparing player workers: %s\n", strerror(mask_error));
        pthread_mutex_destroy(&bridge.lock);
        return 1;
    }

    unsigned int started = 0;
    for (; started < PLAYER_SLOTS; ++started) {
        struct player_slot *slot = &slots[started];
        slot->bridge = &bridge;
        slot->player = started + 1;
        slot->pad.fd = -1;
        const int rc = pthread_create(&slot->thread, NULL, run_slot, slot);
        if (rc) {
            fprintf(stderr, "Starting player %u: %s\n", slot->player, strerror(rc));
            break;
        }
    }
    pthread_sigmask(SIG_SETMASK, &previous_mask, NULL);

    if (started == PLAYER_SLOTS)
        puts("Waiting for up to four NSO GameCube controllers over USB. Press Ctrl+C to stop.");
    while (started == PLAYER_SLOTS && !*stop_requested && !atomic_load(&bridge.stopping)) {
        libusb_device **devices;
        const ssize_t count = libusb_get_device_list(context, &devices);
        if (count < 0) {
            fprintf(stderr, "Scanning USB devices: %s\n", libusb_error_name((int)count));
            break;
        }
        pthread_mutex_lock(&bridge.lock);
        assign_controllers(slots, devices, count);
        pthread_mutex_unlock(&bridge.lock);
        libusb_free_device_list(devices, 1);
        poll(NULL, 0, SCAN_INTERVAL_MS);
    }

    atomic_store(&bridge.stopping, true);
    for (unsigned int i = 0; i < started; ++i) {
        pthread_join(slots[i].thread, NULL);
        if (slots[i].device)
            libusb_unref_device(slots[i].device);
    }
    pthread_mutex_destroy(&bridge.lock);
    return *stop_requested ? 0 : 1;
}
