#include "usb_sound.h"

#include <string.h>

#include "clock_loop.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tusb.h"
#include "usb_ids.h"

#define RATE 48000
#define FRAME_BYTES 4
/* Kept in the buffer after a read: covers the jitter of the computer's packets. */
#define RESERVE 480
#define TOO_MUCH (RESERVE + 2 * SOUND_FRAMES)
/* The range and the step of the aids' own volume. */
#define VOLUME_MIN (-127 * 96)
#define VOLUME_STEP 96

static const char *TAG = "usb";
static usb_phy_handle_t phy;
static volatile bool open;
static volatile bool mute;
/* Lowest until the computer sets it. */
static volatile int16_t volume[2] = {VOLUME_MIN, VOLUME_MIN};
static struct clock_loop loop;
static bool primed;
static struct sound_stats stats;

static void usb_task(void *argument)
{
    (void)argument;
    const tusb_rhport_init_t init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    if (!tusb_rhport_init(0, &init)) {
        ESP_LOGE(TAG, "TinyUSB init failed");
        vTaskDelete(NULL);
    }
    for (;;)
        tud_task();
}

void usb_sound_start(void)
{
    const usb_phy_config_t config = {
        .controller = USB_PHY_CTRL_OTG,
        .target = USB_PHY_TARGET_INT,
        .otg_mode = USB_OTG_MODE_DEVICE,
        .otg_speed = USB_PHY_SPEED_FULL,
    };
    ESP_ERROR_CHECK(usb_new_phy(&config, &phy));
    xTaskCreatePinnedToCore(usb_task, "usb", 4096, NULL, 15, NULL, 1);
}

void usb_sound_release(void)
{
    tud_disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    usb_del_phy(phy);
}

bool usb_sound_read(int16_t stereo[2 * SOUND_FRAMES])
{
    int available = tud_audio_available() / FRAME_BYTES;
    stats.open = open;
    if (!open)
        primed = false;
    if (open && !primed && available >= SOUND_FRAMES + RESERVE) {
        primed = true;
        clock_loop_reset(&loop, RESERVE);
    }
    if (primed && available > TOO_MUCH) {
        stats.overruns++;
        while (available > SOUND_FRAMES + RESERVE) {
            int drop = available - (SOUND_FRAMES + RESERVE);
            drop = drop > SOUND_FRAMES ? SOUND_FRAMES : drop;
            if (tud_audio_read(stereo, (uint16_t)(drop * FRAME_BYTES)) == 0)
                break;
            available -= drop;
        }
    }
    int got = 0;
    if (primed) {
        got = tud_audio_read(stereo, SOUND_FRAMES * FRAME_BYTES) / FRAME_BYTES;
        if (got < SOUND_FRAMES) {
            primed = false;
            stats.underruns += open;
        }
        stats.buffered = available - got;
    }
    memset(stereo + 2 * got, 0, (size_t)(SOUND_FRAMES - got) * FRAME_BYTES);
    if (open)
        tud_audio_fb_set(primed ? clock_loop_update(&loop, stats.buffered) : CLOCK_NOMINAL);
    return got > 0;
}

struct sound_volume usb_sound_volume(void)
{
    return (struct sound_volume){.left = volume[0], .right = volume[1], .mute = mute};
}

void usb_sound_stats(struct sound_stats *out)
{
    *out = stats;
}

/* TinyUSB callbacks. */

void tud_audio_feedback_params_cb(uint8_t function, uint8_t alternate, audio_feedback_params_t *parameters)
{
    (void)function, (void)alternate;
    parameters->method = AUDIO_FEEDBACK_METHOD_DISABLED; /* the value comes from usb_sound_read() */
    parameters->sample_freq = RATE;
}

bool tud_audio_set_itf_cb(uint8_t port, tusb_control_request_t const *request)
{
    (void)port;
    if (tu_u16_low(request->wIndex) == INTERFACE_AUDIO_STREAM && tu_u16_low(request->wValue) != 0) {
        tud_audio_fb_set(CLOCK_NOMINAL);
        open = true;
    }
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t port, tusb_control_request_t const *request)
{
    (void)port, (void)request;
    open = false;
    return true;
}

void tud_umount_cb(void)
{
    open = false;
}

void tud_suspend_cb(bool remote_wakeup)
{
    (void)remote_wakeup;
    open = false;
}

static bool reply(uint8_t port, tusb_control_request_t const *request, void *data, uint16_t length)
{
    return tud_audio_buffer_and_schedule_control_xfer(port, request, data, length);
}

static bool get_clock(uint8_t port, tusb_control_request_t const *request, uint8_t selector)
{
    if (selector == AUDIO20_CS_CTRL_SAM_FREQ && request->bRequest == AUDIO20_CS_REQ_CUR) {
        audio20_control_cur_4_t current = {.bCur = RATE};
        return reply(port, request, &current, sizeof current);
    }
    if (selector == AUDIO20_CS_CTRL_SAM_FREQ && request->bRequest == AUDIO20_CS_REQ_RANGE) {
        audio20_control_range_4_n_t(1) range = {.wNumSubRanges = 1, .subrange = {{RATE, RATE, 0}}};
        return reply(port, request, &range, sizeof range);
    }
    if (selector == AUDIO20_CS_CTRL_CLK_VALID && request->bRequest == AUDIO20_CS_REQ_CUR) {
        audio20_control_cur_1_t valid = {.bCur = 1};
        return reply(port, request, &valid, sizeof valid);
    }
    return false;
}

static bool get_volume(uint8_t port, tusb_control_request_t const *request, uint8_t selector, uint8_t channel)
{
    if (selector == AUDIO20_FU_CTRL_MUTE && request->bRequest == AUDIO20_CS_REQ_CUR && channel == 0) {
        audio20_control_cur_1_t current = {.bCur = mute};
        return reply(port, request, &current, sizeof current);
    }
    if (selector != AUDIO20_FU_CTRL_VOLUME || channel < 1 || channel > 2)
        return false;
    if (request->bRequest == AUDIO20_CS_REQ_CUR) {
        audio20_control_cur_2_t current = {.bCur = volume[channel - 1]};
        return reply(port, request, &current, sizeof current);
    }
    if (request->bRequest == AUDIO20_CS_REQ_RANGE) {
        audio20_control_range_2_n_t(1) range = {.wNumSubRanges = 1, .subrange = {{VOLUME_MIN, 0, VOLUME_STEP}}};
        return reply(port, request, &range, sizeof range);
    }
    return false;
}

bool tud_audio_get_req_entity_cb(uint8_t port, tusb_control_request_t const *request)
{
    uint8_t channel = tu_u16_low(request->wValue), selector = tu_u16_high(request->wValue);
    switch (tu_u16_high(request->wIndex)) {
    case ENTITY_CLOCK:
        return get_clock(port, request, selector);
    case ENTITY_VOLUME:
        return get_volume(port, request, selector, channel);
    default:
        return false;
    }
}

bool tud_audio_set_req_entity_cb(uint8_t port, tusb_control_request_t const *request, uint8_t *data)
{
    (void)port;
    uint8_t channel = tu_u16_low(request->wValue), selector = tu_u16_high(request->wValue);
    uint8_t entity = tu_u16_high(request->wIndex);
    if (request->bRequest != AUDIO20_CS_REQ_CUR)
        return false;
    if (entity == ENTITY_CLOCK) /* one rate only: accepting it again is harmless */
        return selector == AUDIO20_CS_CTRL_SAM_FREQ && request->wLength == 4 && tu_unaligned_read32(data) == RATE;
    if (entity != ENTITY_VOLUME)
        return false;
    if (selector == AUDIO20_FU_CTRL_MUTE && channel == 0 && request->wLength == 1) {
        mute = data[0];
        return true;
    }
    if (selector == AUDIO20_FU_CTRL_VOLUME && channel >= 1 && channel <= 2 && request->wLength == 2) {
        volume[channel - 1] = (int16_t)tu_unaligned_read16(data);
        return true;
    }
    return false;
}
