#include "fade.h"

void fade_start(struct fade *f)
{
    f->done = 0;
}

void fade_apply(struct fade *f, int16_t *samples, size_t count)
{
    for (size_t i = 0; i < count && f->done < FADE_SAMPLES; i++, f->done++)
        samples[i] = (int16_t)((int64_t)samples[i] * f->done / FADE_SAMPLES);
}
