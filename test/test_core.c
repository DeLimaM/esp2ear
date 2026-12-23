#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "activity.h"
#include "asha_proto.h"
#include "clock_loop.h"
#include "downsample.h"
#include "fade.h"

static int failures;
#define CHECK(condition)                                               \
    do {                                                               \
        if (!(condition)) {                                            \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);     \
            failures++;                                                \
        }                                                              \
    } while (0)

static void adverts(void)
{
    struct asha_advert a;
    const uint8_t service_data[] = {2, 1, 6, 9, 0x16, 0xF0, 0xFD, 1, 3, 0x34, 0x44, 0x43, 0x31};
    CHECK(asha_advert_parse(service_data, sizeof service_data, &a));
    CHECK(a.asha && !a.mfi && a.has_id && a.ear == EAR_RIGHT);
    CHECK(memcmp(a.short_id, "\x34\x44\x43\x31", 4) == 0);

    uint8_t left[sizeof service_data];
    memcpy(left, service_data, sizeof left);
    left[8] = 2;
    CHECK(asha_advert_parse(left, sizeof left, &a) && a.ear == EAR_LEFT);

    const uint8_t list[] = {5, 3, 0x0F, 0x18, 0xF0, 0xFD};
    CHECK(asha_advert_parse(list, sizeof list, &a) && a.asha && !a.has_id && a.ear == EAR_UNKNOWN);

    const uint8_t mfi[] = {2,    1,    6,    17,   7,    0x92, 0x15, 0x37, 0x84, 0xe8, 0xcc,
                           0x2c, 0x86, 0x31, 0x44, 0x4a, 0xc7, 0xbd, 0xf4, 0x74, 0x7d};
    CHECK(asha_advert_parse(mfi, sizeof mfi, &a) && a.mfi && !a.asha && !a.has_id);

    const uint8_t short_data[] = {5, 0x16, 0xF0, 0xFD, 1, 3};
    CHECK(asha_advert_parse(short_data, sizeof short_data, &a) && a.asha && !a.has_id);

    const uint8_t other[] = {4, 0x16, 0x0F, 0x18, 90, 5, 9, 'a', 'b', 'c', 'd'};
    CHECK(!asha_advert_parse(other, sizeof other, &a));
    /* Truncated structures, at every length: nothing read past the end (address sanitizer). */
    for (size_t length = 0; length < sizeof mfi; length++) {
        uint8_t *copy = malloc(length ? length : 1);
        memcpy(copy, mfi, length);
        CHECK(!asha_advert_parse(copy, length, &a));
        free(copy);
    }
    const uint8_t empty_structure[] = {0, 3, 3, 0xF0, 0xFD};
    CHECK(!asha_advert_parse(empty_structure, sizeof empty_structure, &a));
}

static void properties(void)
{
    const uint8_t data[17] = {1, 3, 1, 2, 3, 4, 5, 6, 7, 8, 1, 0x20, 0x01, 0, 0, 2, 0};
    struct asha_properties p;
    CHECK(asha_properties_parse(data, sizeof data, &p));
    CHECK(p.version == 1 && p.ear == EAR_RIGHT && p.binaural && p.g722_16k && p.render_delay_ms == 0x120);
    CHECK(asha_short_id_matches((const uint8_t[]){5, 6, 7, 8}, p.id));
    CHECK(!asha_short_id_matches((const uint8_t[]){1, 2, 3, 4}, p.id));
    CHECK(!asha_properties_parse(data, 16, &p));
}

static void commands(void)
{
    uint8_t start[ASHA_START_BYTES];
    asha_start_command(start, -50, true);
    CHECK(memcmp(start, (const uint8_t[]){1, 1, 3, 0xCE, 1}, sizeof start) == 0);

    CHECK(asha_volume(0, false, 0) == 0);
    CHECK(asha_volume(0, false, -32) == -32);
    CHECK(asha_volume(-24 * 256, false, -32) == -96);
    CHECK(asha_volume(-24 * 256, true, 0) == ASHA_VOLUME_MUTE);
    CHECK(asha_volume(-32768, false, 0) == ASHA_VOLUME_MIN);
    CHECK(asha_volume(-47 * 256, false, -127) == ASHA_VOLUME_MIN);
    CHECK(asha_volume(1000, false, 10) == 0); /* never above full scale */
}

/* RMS of the output for a sine on one ear, relative to the input's. */
static double response(double frequency, int ear, double *other)
{
    struct downsampler d;
    downsample_init(&d);
    double sum[2] = {0};
    int count = 0;
    for (int block = 0; block < 10; block++) {
        int16_t in[960 * 2] = {0}, out[2][320];
        for (int i = 0; i < 960; i++)
            in[2 * i + ear] = (int16_t)lrint(10000 * sin(2 * M_PI * frequency * (block * 960 + i) / 48000));
        downsample_run(&d, in, 960, out[0], out[1]);
        if (block == 0)
            continue;
        for (int i = 0; i < 320; i++, count++)
            for (int e = 0; e < 2; e++)
                sum[e] += (double)out[e][i] * out[e][i];
    }
    *other = sqrt(sum[!ear] / count);
    return sqrt(sum[ear] / count) / (10000 / sqrt(2));
}

static void downsampling(void)
{
    double other;
    CHECK(fabs(response(100, 0, &other) - 1) < 0.01 && other == 0);
    CHECK(fabs(response(1000, 1, &other) - 1) < 0.01 && other == 0);
    CHECK(fabs(response(5500, 0, &other) - 1) < 0.05);
    CHECK(response(9500, 0, &other) < 0.01); /* would fold back to 6.5 kHz */
    CHECK(response(15000, 1, &other) < 0.001);

    /* A full scale step overshoots: it must clip, not wrap. */
    struct downsampler d;
    downsample_init(&d);
    int16_t in[960 * 2], left[320], right[320];
    for (int i = 0; i < 960; i++) {
        in[2 * i] = 32767;
        in[2 * i + 1] = -32768;
    }
    downsample_run(&d, in, 960, left, right);
    int highest = 0, lowest = 0;
    for (int i = 40; i < 320; i++) {
        CHECK(left[i] > 30000 && right[i] < -30000);
    }
    for (int i = 0; i < 320; i++) {
        highest = left[i] > highest ? left[i] : highest;
        lowest = right[i] < lowest ? right[i] : lowest;
    }
    CHECK(highest == 32767 && lowest == -32768);
}

static void fades(void)
{
    struct fade f;
    int16_t block[320];
    fade_start(&f);
    int previous = -1;
    for (int n = 0; n < FADE_SAMPLES / 320 + 2; n++) {
        for (int i = 0; i < 320; i++)
            block[i] = 10000;
        fade_apply(&f, block, 320);
        CHECK(block[0] >= previous && block[319] >= block[0]);
        CHECK(n > 0 || block[0] == 0);
        previous = block[319];
    }
    CHECK(previous == 10000 && block[0] == 10000);
}

/* A computer that obeys the feedback, with a clock off by `ppm`: the level must settle near the target. */
static void clock_follows(double ppm)
{
    struct clock_loop c;
    clock_loop_reset(&c, 480);
    double level = 480, sent = 0;
    uint32_t rate = CLOCK_NOMINAL;
    int lowest = 100000, highest = 0;
    for (int tick = 0; tick < 50 * 600; tick++) {
        double before = floor(sent);
        sent += rate / 65536.0 * 20 * (1 + ppm / 1e6);
        level += floor(sent) - before - 960;
        rate = clock_loop_update(&c, (int)level);
        if (tick > 50 * 60) {
            lowest = level < lowest ? (int)level : lowest;
            highest = level > highest ? (int)level : highest;
        }
    }
    CHECK(lowest > 384 && highest < 576);
}

static void clocks(void)
{
    clock_follows(0);
    clock_follows(200);
    clock_follows(-200);
    struct clock_loop c;
    clock_loop_reset(&c, 480);
    uint32_t rate = 0;
    for (int i = 0; i < 1000; i++)
        rate = clock_loop_update(&c, 100000);
    CHECK(rate == (uint32_t)(47.75 * 65536));
    for (int i = 0; i < 1000; i++)
        rate = clock_loop_update(&c, -100000);
    CHECK(rate == (uint32_t)(48.25 * 65536));
}

static void activities(void)
{
    struct activity a = {0};
    CHECK(!activity_update(&a, true, 0, 20));
    CHECK(!activity_update(&a, false, 1000, 20));
    CHECK(activity_update(&a, true, 1000, 20));
    CHECK(activity_update(&a, false, 0, 2980));
    CHECK(!activity_update(&a, false, 0, 20));
    CHECK(activity_update(&a, true, 1000, 20));
    CHECK(activity_update(&a, true, 0, 29980));
    CHECK(activity_update(&a, true, 50, 20));
    CHECK(activity_update(&a, true, 0, 29980));
    CHECK(!activity_update(&a, true, 0, 20));

    /* A player that pauses, then closes and reopens the device: only the closed time counts for the short delay. */
    CHECK(activity_update(&a, true, 1000, 20));
    CHECK(activity_update(&a, true, 0, 5000));
    CHECK(activity_update(&a, false, 0, 500));
    CHECK(activity_update(&a, true, 0, 20));
    CHECK(activity_update(&a, false, 0, 2980));
    CHECK(!activity_update(&a, false, 0, 20));
}

int main(void)
{
    adverts();
    properties();
    commands();
    downsampling();
    fades();
    clocks();
    activities();
    printf(failures ? "%d failures\n" : "all core tests pass\n", failures);
    return failures != 0;
}
