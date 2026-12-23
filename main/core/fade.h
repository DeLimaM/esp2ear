/* Raises the sound from silence at the start of a stream, instead of a sudden onset in the ear. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define FADE_SAMPLES 16000 /* 1 s at 16 kHz */

struct fade {
    int done;
};

void fade_start(struct fade *f);
void fade_apply(struct fade *f, int16_t *samples, size_t count);
