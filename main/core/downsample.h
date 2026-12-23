/* 48 kHz stereo to 16 kHz left and right, through a low pass at the edge of what ASHA carries (8 kHz). */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define DOWNSAMPLE_RATIO 3
#define DOWNSAMPLE_TAPS 96

struct downsampler {
    float taps[DOWNSAMPLE_TAPS];
    float history[2][2 * DOWNSAMPLE_TAPS]; /* each sample stored twice: the last TAPS are always contiguous */
    size_t at;
};

void downsample_init(struct downsampler *d);
/* `frames` input pairs, a multiple of 3. */
void downsample_run(struct downsampler *d, const int16_t *stereo, size_t frames, int16_t *left, int16_t *right);
