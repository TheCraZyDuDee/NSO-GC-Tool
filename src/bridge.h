#ifndef NSO_GC_BRIDGE_H
#define NSO_GC_BRIDGE_H

#include <libusb.h>
#include <signal.h>
#include <time.h>

static inline uint64_t nso_milliseconds(struct timespec now)
{
    return (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
}

int nso_run_bridge(libusb_context *context, const volatile sig_atomic_t *stop_requested);

#endif
