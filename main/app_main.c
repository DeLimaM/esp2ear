/* USB sound card for ASHA hearing aids, on an ESP32-S3. README.md describes the whole. */
#include "asha_link.h"
#include "console.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"
#include "stream.h"
#include "usb_sound.h"

#define BUTTON GPIO_NUM_0 /* BOOT */
#define POLL_MS 50
#define PAIR_MS 3000
#define REPORT_MS 60000

void app_main(void)
{
    console_start();
    settings_load();
    usb_sound_start();
    stream_start();

    const gpio_config_t button = {
        .pin_bit_mask = 1ULL << BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&button);
    int held = 0, since_report = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        if (gpio_get_level(BUTTON) == 0) {
            held += POLL_MS;
            if (held == PAIR_MS)
                asha_link_pair();
        } else {
            if (held > 0 && held < PAIR_MS)
                asha_link_restart_stream();
            held = 0;
        }
        since_report += POLL_MS;
        if (since_report >= REPORT_MS) {
            since_report = 0;
            if (asha_link_streaming())
                asha_link_status();
        }
    }
}
