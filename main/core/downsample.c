#include "downsample.h"

#include <math.h>
#include <string.h>

#define PI 3.14159265358979f
#define CUTOFF (7250.0f / 48000.0f)

void downsample_init(struct downsampler *d)
{
    memset(d, 0, sizeof *d);
    float sum = 0;
    for (int i = 0; i < DOWNSAMPLE_TAPS; i++) {
        float t = (float)i - (DOWNSAMPLE_TAPS - 1) / 2.0f; /* never 0: the number of taps is even */
        float phase = 2 * PI * (float)i / (DOWNSAMPLE_TAPS - 1);
        float blackman = 0.42f - 0.5f * cosf(phase) + 0.08f * cosf(2 * phase);
        d->taps[i] = sinf(2 * PI * CUTOFF * t) / (PI * t) * blackman;
        sum += d->taps[i];
    }
    for (int i = 0; i < DOWNSAMPLE_TAPS; i++)
        d->taps[i] /= sum;
}

static int16_t clip(float value)
{
    return (int16_t)(value > 32767 ? 32767 : value < -32768 ? -32768 : lrintf(value));
}

void downsample_run(struct downsampler *d, const int16_t *stereo, size_t frames, int16_t *left, int16_t *right)
{
    int16_t *out[2] = {left, right};
    size_t outputs = frames / DOWNSAMPLE_RATIO;
    for (size_t n = 0; n < outputs; n++) {
        for (int k = 0; k < DOWNSAMPLE_RATIO; k++, stereo += 2) {
            for (int ear = 0; ear < 2; ear++) {
                d->history[ear][d->at] = stereo[ear];
                d->history[ear][d->at + DOWNSAMPLE_TAPS] = stereo[ear];
            }
            d->at = (d->at + 1) % DOWNSAMPLE_TAPS;
        }
        for (int ear = 0; ear < 2; ear++) {
            const float *x = &d->history[ear][d->at];
            float sum = 0;
            for (int i = 0; i < DOWNSAMPLE_TAPS; i++)
                sum += x[i] * d->taps[i];
            out[ear][n] = clip(sum);
        }
    }
}
