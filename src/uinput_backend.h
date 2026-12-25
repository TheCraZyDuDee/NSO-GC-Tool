#ifndef NSO_GC_UINPUT_BACKEND_H
#define NSO_GC_UINPUT_BACKEND_H

#include "ff.h"
#include "protocol.h"

struct nso_pad {
    int fd;
    struct nso_state previous;
    struct gc_ff_effect effects[GC_FF_MAX_EFFECTS];
};

extern const char *const nso_button_names[NSO_BUTTON_COUNT];

int nso_pad_open(struct nso_pad *pad, unsigned int player);
int nso_pad_check_access(void);
int nso_pad_write(struct nso_pad *pad, const struct nso_state *state);
/* Pass NULL while waiting for USB to service uploads/erases and discard playback. */
int nso_pad_service_ff(struct nso_pad *pad, const struct timespec *now);
void nso_pad_close(struct nso_pad *pad);

#endif
