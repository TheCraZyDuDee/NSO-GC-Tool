#ifndef NSO_GC_USB_H
#define NSO_GC_USB_H

#include <libusb.h>
#include <stdatomic.h>

#include "ff.h"

struct nso_usb {
    libusb_device_handle *handle;
    bool owns_hid;
    bool owns_commands;
    unsigned int rumble_sequence;
    struct nso_rumble rumble;
    struct libusb_transfer *output;
    uint8_t output_report[NSO_REPORT_SIZE];
    atomic_int output_status;
};

struct nso_usb_location {
    uint8_t bus;
    uint8_t depth;
    uint8_t ports[7];
};

bool nso_usb_is_controller(libusb_device *device);
struct nso_usb_location nso_usb_location(libusb_device *device);
int nso_usb_open_device(libusb_device *device, struct nso_usb *usb);
int nso_usb_open(libusb_context *context, struct nso_usb *usb);
int nso_usb_check_access(libusb_context *context);
int nso_usb_initialize(struct nso_usb *usb, struct nso_calibration *cal);
int nso_usb_read(struct nso_usb *usb, uint8_t report[NSO_REPORT_SIZE]);
int nso_usb_service_rumble(struct nso_usb *usb, uint16_t magnitude, const struct timespec *now);
int nso_usb_finish_rumble(struct nso_usb *usb, libusb_context *context);
int nso_usb_set_player_leds(struct nso_usb *usb, unsigned int player);
void nso_usb_close(struct nso_usb *usb);

#endif
