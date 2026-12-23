/* Decides when to stream: the aids lower their microphones and spend battery while a stream runs, so it runs only when
 * the computer plays something. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct activity {
    bool active;
    uint32_t silent_ms; /* since the last audible sample */
    uint32_t closed_ms; /* since the last sample of any kind */
};

/* `playing`: the computer sends samples; `peak`: the loudest one of the last `elapsed_ms`. */
bool activity_update(struct activity *a, bool playing, int peak, uint32_t elapsed_ms);
