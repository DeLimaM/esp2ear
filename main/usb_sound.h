/* The sound card the computer sees. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SOUND_FRAMES 960 /* 20 ms at 48 kHz */

struct sound_volume {
    int16_t left, right; /* 1/256 dB, 0 = full */
    bool mute;
};

struct sound_stats {
    bool open;       /* the computer has opened the output */
    int buffered;    /* samples left after the last read */
    unsigned underruns, overruns;
};

void usb_sound_start(void);
/* Fills 20 ms of stereo, with silence when the computer sends nothing; true when the samples come from it. To call
 * every 20 ms: the pace of the calls is the clock the computer is asked to follow. */
bool usb_sound_read(int16_t stereo[2 * SOUND_FRAMES]);
struct sound_volume usb_sound_volume(void);
void usb_sound_stats(struct sound_stats *out);
/* Leaves the bus and gives the USB pins back to the chip's serial/JTAG bridge. */
void usb_sound_release(void);
