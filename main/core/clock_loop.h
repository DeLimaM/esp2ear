/* Keeps the USB buffer at a constant level by telling the computer how fast to send (USB audio feedback): the hearing
 * aids are fed on the board's clock, which the computer does not follow by itself. */
#pragma once

#include <stdint.h>

#define CLOCK_NOMINAL (48u << 16) /* samples per ms, 16.16 */

struct clock_loop {
    int target; /* samples to keep in the buffer after a read */
    float level;
};

void clock_loop_reset(struct clock_loop *c, int target);
/* To call every 20 ms with the samples left after the read; returns the rate to ask for, 16.16 samples per ms. */
uint32_t clock_loop_update(struct clock_loop *c, int level);
