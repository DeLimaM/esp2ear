#include "activity.h"

#define AUDIBLE_PEAK 4
#define STOP_AFTER_CLOSED_MS 3000 /* a player closes and reopens the device between two tracks */
#define STOP_AFTER_SILENCE_MS 30000

bool activity_update(struct activity *a, bool playing, int peak, uint32_t elapsed_ms)
{
    a->closed_ms = playing ? 0 : a->closed_ms + elapsed_ms;
    if (playing && peak >= AUDIBLE_PEAK) {
        a->active = true;
        a->silent_ms = 0;
    } else if (a->active) {
        a->silent_ms += elapsed_ms;
        if (a->silent_ms >= STOP_AFTER_SILENCE_MS || a->closed_ms >= STOP_AFTER_CLOSED_MS)
            a->active = false;
    }
    return a->active;
}
