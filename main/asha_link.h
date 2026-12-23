/* Bluetooth side: finds the hearing aids, keeps them connected and sends them the sound (ASHA). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LINK_SAMPLES 320 /* 20 ms at 16 kHz */

struct link_block {
    bool stream;          /* false: the stream stops, the aids stay connected */
    int8_t volume[2];     /* ASHA volume, indexed by enum asha_ear */
    int16_t (*pcm)[LINK_SAMPLES]; /* two channels, indexed by enum asha_ear */
};

/* `unblocked` is called, from the Bluetooth task, when asha_link_flush() has something to do. */
void asha_link_start(void (*unblocked)(void));
/* To call every 20 ms, from the task that also calls asha_link_flush(). */
void asha_link_tick(const struct link_block *block);
void asha_link_flush(void);

/* Accepts new aids for three minutes. */
void asha_link_pair(void);
void asha_link_forget(void);
/* Stops and starts the stream again on both aids. */
void asha_link_restart_stream(void);
void asha_link_status(void);
bool asha_link_streaming(void);
