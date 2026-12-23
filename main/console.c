#include "console.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asha_link.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"
#include "soc/rtc_cntl_reg.h"
#include "tusb.h"
#include "usb_sound.h"

#define KEPT 16384 /* power of 2 */

static char kept[KEPT];
static uint32_t written, sent;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

static void keep(const char *text, int length)
{
    portENTER_CRITICAL(&lock);
    for (int i = 0; i < length; i++)
        kept[written++ % KEPT] = text[i];
    if (written - sent > KEPT)
        sent = written - KEPT;
    portEXIT_CRITICAL(&lock);
}

static int log_line(const char *format, va_list arguments)
{
    char line[256];
    int length = vsnprintf(line, sizeof line, format, arguments);
    if (length >= (int)sizeof line) {
        length = sizeof line - 1;
        line[length - 1] = '\n';
    }
    if (length > 0)
        keep(line, length);
    return length;
}

void console_printf(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    log_line(format, arguments);
    va_end(arguments);
}

static void flush(void)
{
    char chunk[128];
    while (tud_cdc_connected()) {
        uint32_t room = tud_cdc_write_available(), count = 0;
        portENTER_CRITICAL(&lock);
        while (count < sizeof chunk && count < room && sent != written)
            chunk[count++] = kept[sent++ % KEPT];
        portEXIT_CRITICAL(&lock);
        if (count == 0)
            break;
        tud_cdc_write(chunk, count);
        tud_cdc_write_flush();
    }
}

/* Restarts into the ROM's download mode, for esptool. */
static void restart_for_flashing(void)
{
    usb_sound_release();
    REG_CLR_BIT(RTC_CNTL_USB_CONF_REG,
                RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL | RTC_CNTL_USB_PAD_ENABLE);
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

static void status(void)
{
    struct sound_volume volume = usb_sound_volume();
    struct sound_stats sound;
    usb_sound_stats(&sound);
    console_printf("computer: output %s, volume %.1f / %.1f dB%s, buffered %d, underruns %u, overruns %u\n",
                   sound.open ? "open" : "closed", volume.left / 256.0, volume.right / 256.0,
                   volume.mute ? " muted" : "", sound.buffered, sound.underruns, sound.overruns);
    console_printf("level: %d of -127..0 (%.1f dB) at full computer volume\n", settings_level(),
                   settings_level() * 0.375);
    asha_link_status();
    console_printf("memory: %u free, %u at the lowest\n", (unsigned)esp_get_free_heap_size(),
                   (unsigned)esp_get_minimum_free_heap_size());
}

static void run(char *line)
{
    char *name = strtok(line, " ");
    char *argument = strtok(NULL, " ");
    if (name == NULL)
        return;
    if (strcmp(name, "status") == 0) {
        status();
    } else if (strcmp(name, "pair") == 0) {
        asha_link_pair();
    } else if (strcmp(name, "forget") == 0) {
        asha_link_forget();
    } else if (strcmp(name, "restart") == 0) {
        asha_link_restart_stream();
    } else if (strcmp(name, "level") == 0 && argument) {
        long level = strtol(argument, NULL, 10);
        if (level < -127 || level > 0)
            console_printf("level: from -127 to 0\n");
        else
            settings_set_level((int8_t)level);
    } else if (strcmp(name, "flash") == 0) {
        restart_for_flashing();
    } else if (strcmp(name, "help") == 0) {
        console_printf("status | pair | forget | level <-127..0> | restart | flash\n");
    }
}

static void console_task(void *argument)
{
    (void)argument;
    char line[80];
    size_t length = 0;
    for (;;) {
        flush();
        char c;
        while (tud_cdc_available() && tud_cdc_read(&c, 1) == 1) {
            if (c == '\r' || c == '\n') {
                line[length] = 0;
                length = 0;
                run(line);
            } else if (length < sizeof line - 1) {
                line[length++] = c;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void console_start(void)
{
    REG_CLR_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_log_set_vprintf(log_line);
    xTaskCreatePinnedToCore(console_task, "console", 4096, NULL, 3, NULL, 1);
}
