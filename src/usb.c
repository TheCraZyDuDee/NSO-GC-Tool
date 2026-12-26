#include "usb.h"

#include <stdio.h>
#include <string.h>

enum {
    HID_INTERFACE = 0, COMMAND_INTERFACE = 1,
    HID_IN = 0x81, HID_OUT = 0x01, COMMAND_IN = 0x82, COMMAND_OUT = 0x02,
    COMMAND_TIMEOUT_MS = 150,
};

void nso_usb_close(struct nso_usb *usb)
{
    if (!usb->handle)
        return;

    if (usb->owns_hid)
        libusb_release_interface(usb->handle, HID_INTERFACE);
    if (usb->owns_commands)
        libusb_release_interface(usb->handle, COMMAND_INTERFACE);
    libusb_close(usb->handle);
    *usb = (struct nso_usb){0};
}

bool nso_usb_is_controller(libusb_device *device)
{
    struct libusb_device_descriptor desc;
    return libusb_get_device_descriptor(device, &desc) == 0 &&
           desc.idVendor == NSO_VENDOR && desc.idProduct == NSO_PRODUCT;
}

struct nso_usb_location nso_usb_location(libusb_device *device)
{
    struct nso_usb_location location = {.bus = libusb_get_bus_number(device)};
    const int depth = libusb_get_port_numbers(device, location.ports, sizeof(location.ports));
    if (depth > 0) {
        location.depth = (uint8_t)depth;
    } else {
        /* USB address is only a fallback when topology is unavailable. */
        memset(location.ports, 0, sizeof(location.ports));
        location.ports[0] = libusb_get_device_address(device);
    }
    return location;
}

int nso_usb_open_device(libusb_device *device, struct nso_usb *usb)
{
    int result = libusb_open(device, &usb->handle);
    if (result < 0)
        return result;

    result = libusb_set_auto_detach_kernel_driver(usb->handle, 1);
    if (result == 0)
        result = libusb_claim_interface(usb->handle, COMMAND_INTERFACE);
    if (result == 0) {
        usb->owns_commands = true;
        result = libusb_claim_interface(usb->handle, HID_INTERFACE);
    }
    if (result == 0)
        usb->owns_hid = true;
    else
        nso_usb_close(usb);
    return result;
}

static int open_matching(libusb_context *context, struct nso_usb *usb)
{
    libusb_device **devices;
    const ssize_t count = libusb_get_device_list(context, &devices);
    if (count < 0)
        return (int)count;

    int result = LIBUSB_ERROR_NO_DEVICE;
    for (ssize_t i = 0; i < count; ++i) {
        if (!nso_usb_is_controller(devices[i]))
            continue;
        if (usb) {
            result = nso_usb_open_device(devices[i], usb);
            if (result == 0)
                break;
        } else {
            libusb_device_handle *handle;
            result = libusb_open(devices[i], &handle);
            if (result < 0)
                break;
            libusb_close(handle);
        }
    }

    libusb_free_device_list(devices, 1);
    return result;
}

int nso_usb_open(libusb_context *context, struct nso_usb *usb)
{
    return open_matching(context, usb);
}

int nso_usb_check_access(libusb_context *context)
{
    return open_matching(context, NULL);
}

static int command(struct nso_usb *usb, uint8_t group, uint8_t operation,
                   const uint8_t *payload, uint8_t length, uint8_t reply[64])
{
    uint8_t request[64] = {group, 0x91, 0, operation, 0, length, 0, 0};
    if (length)
        memcpy(request + 8, payload, length);

    int transferred;
    const int size = 8 + length;
    int rc = libusb_bulk_transfer(usb->handle, COMMAND_OUT, request, size,
                                  &transferred, COMMAND_TIMEOUT_MS);
    if (rc < 0)
        return rc;
    if (transferred != size)
        return LIBUSB_ERROR_IO;

    /* Drain any late response to an earlier command before accepting this one. */
    for (unsigned int attempt = 0; attempt < 4; ++attempt) {
        rc = libusb_bulk_transfer(usb->handle, COMMAND_IN, reply, 64,
                                  &transferred, COMMAND_TIMEOUT_MS);
        if (rc < 0)
            return rc;
        if (transferred < 8 || reply[0] != group || reply[3] != operation)
            continue;
        if (group == 0x02 && operation == 0x04 &&
            (transferred < 16 || memcmp(reply + 12, payload + 4, 4) != 0))
            continue;
        return (reply[5] & 0x80) ? transferred : LIBUSB_ERROR_IO;
    }
    return LIBUSB_ERROR_IO;
}

static bool read_calibration(struct nso_usb *usb, uint32_t address,
                             uint8_t *data, uint8_t size)
{
    const uint8_t request[8] = {
        size, 0x7e, 0, 0, (uint8_t)address, (uint8_t)(address >> 8),
        (uint8_t)(address >> 16), (uint8_t)(address >> 24)
    };
    uint8_t reply[64];
    const int rc = command(usb, 0x02, 0x04, request, sizeof(request), reply);
    if (rc < 16 + size || reply[8] != size)
        return false;
    memcpy(data, reply + 16, size);
    return true;
}

int nso_usb_set_player_leds(struct nso_usb *usb, unsigned int player)
{
    static const uint8_t patterns[] = {0, 0x01, 0x03, 0x07, 0x0f};
    if (player >= sizeof(patterns))
        return LIBUSB_ERROR_INVALID_PARAM;
    const uint8_t payload[8] = {patterns[player]};
    uint8_t reply[64];
    const int rc = command(usb, 0x09, 0x07, payload, sizeof(payload), reply);
    return rc < 0 ? rc : 0;
}

int nso_usb_initialize(struct nso_usb *usb, struct nso_calibration *cal)
{
    static const struct {
        uint8_t group, operation, length, payload[8];
    } setup[] = {
        {0x0c, 0x02, 4, {0x23}}, /* Set the button, axis and rumble feature mask. */
        {0x0c, 0x04, 4, {0x23}}, /* Enable those features. */
        {0x11, 0x01, 0, {0}},   /* Initialize the rumble engine. */
        {0x03, 0x0a, 4, {0x05}}, /* Select the unified input report. */
        {0x03, 0x0d, 8, {1, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}},
    };
    static const uint32_t factory[2] = {0x130a8, 0x130e8};
    static const uint32_t user[2] = {0x1fc040, 0x1fc080};

    nso_calibration_defaults(cal);
    for (size_t stick = 0; stick < 2; ++stick) {
        uint8_t data[11];
        if (read_calibration(usb, user[stick], data, sizeof(data)) &&
            data[0] == 0xb2 && data[1] == 0xa1 &&
            nso_stick_calibrate(cal->stick + 2 * stick, data + 2))
            continue;
        if (!read_calibration(usb, factory[stick], data, 9) ||
            !nso_stick_calibrate(cal->stick + 2 * stick, data))
            fprintf(stderr, "Using default calibration for the %s stick\n",
                    stick ? "C" : "main");
    }
    uint8_t zero[2];
    if (read_calibration(usb, 0x13140, zero, sizeof(zero))) {
        for (size_t i = 0; i < 2; ++i) {
            if (zero[i] < 128)
                cal->trigger_zero[i] = zero[i];
        }
    }

    uint8_t reply[64];
    for (size_t i = 0; i < sizeof(setup) / sizeof(*setup); ++i) {
        const int rc = command(usb, setup[i].group, setup[i].operation,
                               setup[i].payload, setup[i].length, reply);
        if (rc < 0) {
            fprintf(stderr, "Controller command %02x/%02x failed\n",
                    setup[i].group, setup[i].operation);
            return rc;
        }
    }
    return 0;
}

int nso_usb_read(struct nso_usb *usb, uint8_t report[NSO_REPORT_SIZE])
{
    int transferred;
    const int rc = libusb_interrupt_transfer(usb->handle, HID_IN, report,
                                            NSO_REPORT_SIZE, &transferred, 8);
    return rc < 0 ? rc : transferred;
}

static int send_stop(struct nso_usb *usb)
{
    uint8_t report[NSO_REPORT_SIZE];
    nso_rumble_report(report, usb->rumble_sequence++, NSO_MOTOR_STOP);
    int transferred;
    const int rc = libusb_interrupt_transfer(usb->handle, HID_OUT, report,
                                            NSO_REPORT_SIZE, &transferred, 30);
    if (rc < 0)
        return rc;
    return transferred == NSO_REPORT_SIZE ? 0 : LIBUSB_ERROR_IO;
}

enum { OUTPUT_PENDING = 1 };

static void LIBUSB_CALL output_complete(struct libusb_transfer *transfer)
{
    struct nso_usb *usb = transfer->user_data;
    int status = LIBUSB_ERROR_IO;
    if (transfer->status == LIBUSB_TRANSFER_COMPLETED && transfer->actual_length == NSO_REPORT_SIZE)
        status = 0;
    else if (transfer->status == LIBUSB_TRANSFER_NO_DEVICE)
        status = LIBUSB_ERROR_NO_DEVICE;
    else if (transfer->status == LIBUSB_TRANSFER_TIMED_OUT)
        status = LIBUSB_ERROR_TIMEOUT;
    /* A different player can dispatch this callback while reading its own pad. */
    atomic_store(&usb->output_status, status);
}

int nso_usb_service_rumble(struct nso_usb *usb, uint16_t magnitude, const struct timespec *now)
{
    const int status = atomic_load(&usb->output_status);
    if (status == OUTPUT_PENDING)
        return 0;
    if (status < 0)
        return status;

    const enum nso_motor motor = nso_rumble_step(&usb->rumble, magnitude, nso_nanoseconds(now));
    if (motor == NSO_MOTOR_IDLE)
        return 0;

    if (!usb->output) {
        usb->output = libusb_alloc_transfer(0);
        if (!usb->output)
            return LIBUSB_ERROR_NO_MEM;
        libusb_fill_interrupt_transfer(usb->output, usb->handle, HID_OUT,
                                      usb->output_report, NSO_REPORT_SIZE, output_complete, usb, 30);
    }

    /* The synchronous input read already pumps libusb events. Keep just one
       output in flight so a slow endpoint cannot build up stale pulses. */
    nso_rumble_report(usb->output_report, usb->rumble_sequence++, motor);
    atomic_store(&usb->output_status, OUTPUT_PENDING);
    const int rc = libusb_submit_transfer(usb->output);
    if (rc < 0)
        atomic_store(&usb->output_status, rc);
    return rc;
}

int nso_usb_finish_rumble(struct nso_usb *usb, libusb_context *context)
{
    if (!usb->output)
        return 0;
    /* Only teardown waits for the last transfer, before releasing its buffer. */
    while (atomic_load(&usb->output_status) == OUTPUT_PENDING) {
        struct timeval timeout = {.tv_usec = 10000};
        libusb_handle_events_timeout(context, &timeout);
    }
    const int status = atomic_load(&usb->output_status);
    int stop_result = 0;
    if (status != LIBUSB_ERROR_NO_DEVICE && (usb->rumble.next_ns || status < 0))
        stop_result = send_stop(usb);
    libusb_free_transfer(usb->output);
    usb->output = NULL;
    return status < 0 ? status : stop_result;
}
