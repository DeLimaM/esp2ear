#include "stream.h"

#include <stdlib.h>

#include "activity.h"
#include "asha_link.h"
#include "asha_proto.h"
#include "downsample.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"
#include "usb_sound.h"

#define PERIOD_US 20000
#define TICK 1u
#define UNBLOCKED 2u

static TaskHandle_t task;

static void on_timer(void *argument)
{
    (void)argument;
    xTaskNotify(task, TICK, eSetBits);
}

static void on_unblocked(void)
{
    xTaskNotify(task, UNBLOCKED, eSetBits);
}

static int peak(const int16_t *samples, int count)
{
    int highest = 0;
    for (int i = 0; i < count; i++)
        highest = abs(samples[i]) > highest ? abs(samples[i]) : highest;
    return highest;
}

static void tick(void)
{
    static int16_t stereo[2 * SOUND_FRAMES], pcm[2][LINK_SAMPLES];
    static struct downsampler filter;
    static struct activity activity;
    static bool started;
    if (!started) {
        downsample_init(&filter);
        started = true;
    }
    bool playing = usb_sound_read(stereo);
    struct sound_volume volume = usb_sound_volume();
    int8_t level = settings_level();
    downsample_run(&filter, stereo, SOUND_FRAMES, pcm[EAR_LEFT], pcm[EAR_RIGHT]);
    const struct link_block block = {
        .stream = activity_update(&activity, playing, peak(stereo, 2 * SOUND_FRAMES), PERIOD_US / 1000),
        .volume = {asha_volume(volume.left, volume.mute, level), asha_volume(volume.right, volume.mute, level)},
        .pcm = pcm,
    };
    asha_link_tick(&block);
}

static void stream_task(void *argument)
{
    (void)argument;
    for (;;) {
        uint32_t events = 0;
        xTaskNotifyWait(0, UINT32_MAX, &events, portMAX_DELAY);
        if (events & UNBLOCKED)
            asha_link_flush();
        if (events & TICK)
            tick();
    }
}

void stream_start(void)
{
    /* Created before the Bluetooth link, which notifies it. */
    xTaskCreatePinnedToCore(stream_task, "stream", 6144, NULL, 12, &task, 1);
    asha_link_start(on_unblocked);
    const esp_timer_create_args_t arguments = {.callback = on_timer, .name = "stream"};
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&arguments, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, PERIOD_US));
}
