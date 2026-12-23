#include "clock_loop.h"

#define SMOOTHING (1.0f / 16)     /* the level moves by whole 1 ms packets */
#define CORRECTION_MS 2000.0f     /* time to absorb a level error */
#define CORRECTION_MAX 0.25f      /* samples per ms, 0.5 % */

void clock_loop_reset(struct clock_loop *c, int target)
{
    c->target = target;
    c->level = (float)target;
}

uint32_t clock_loop_update(struct clock_loop *c, int level)
{
    c->level += ((float)level - c->level) * SMOOTHING;
    float correction = ((float)c->target - c->level) / CORRECTION_MS;
    if (correction > CORRECTION_MAX)
        correction = CORRECTION_MAX;
    if (correction < -CORRECTION_MAX)
        correction = -CORRECTION_MAX;
    return (uint32_t)((48.0f + correction) * 65536.0f);
}
