/*
 * ASHA central for a set of two hearing aids. The sequence (parameters, encryption, discovery, audio channel, then
 * notifications, volume and START) and the handling of the group come from BT_aides, (c) 2026 Jose Luu, MIT license.
 *
 * Each aid has a slot. The Bluetooth callbacks bring it to READY; asha_link_tick(), called every 20 ms, decides alone
 * when to start and stop the streams, and feeds them. `mutex` guards the slots; it is recursive because NimBLE calls
 * back within some of its own functions.
 */
#include "asha_link.h"

#include <string.h>

#include "asha_proto.h"
#include "console.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fade.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "g722_encoder.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "settings.h"

#include "esp_central.h" /* needs the NimBLE headers before it */

void ble_store_config_init(void);

#define SLOTS 2
#define SECOND 1000000LL

/* 20 ms between radio exchanges, one ASHA frame each; the event length is the one Android asks for. */
#define INTERVAL 16 /* 1.25 ms */
#define LATENCY 10
#define SUPERVISION 200 /* 10 ms */
#define EVENT_LENGTH 12 /* 0.625 ms */

#define PAIRING_US (180 * SECOND)
#define PAIRING_RSSI (-70) /* aids in the hand or worn next to the board, not a neighbour's */
#define SETUP_US (30 * SECOND)
#define START_US (3 * SECOND)
#define STOP_US (1 * SECOND)
#define START_TRIES 3
#define BLOCKED_US (1 * SECOND) /* a channel whose credits stay out this long does not recover */
#define VOLUME_TICKS 3
/* Oticon aids drop the link when a bonded central encrypts right after the connection. */
#define ENCRYPTION_DELAY_MS 300
#define HOUSEKEEPING_MS 500

#define QUEUE 6 /* encoded frames waiting for credits */
#define COC_MTU 512
#define COC_BUFFERS 24
#define COC_BLOCK (COC_MTU + 64)

#define LOCK() xSemaphoreTakeRecursive(mutex, portMAX_DELAY)
#define UNLOCK() xSemaphoreGiveRecursive(mutex)

static const char *TAG = "asha";

static const ble_uuid16_t service_uuid = BLE_UUID16_INIT(0xFDF0);
static const ble_uuid16_t database_hash_uuid = BLE_UUID16_INIT(0x2B2A);
static const ble_uuid16_t cccd_uuid = BLE_UUID16_INIT(BLE_GATT_DSC_CLT_CFG_UUID16);
/* 6333651e-c481-4a3e-9169-7c902aad37bb */
static const ble_uuid128_t properties_uuid = BLE_UUID128_INIT(0xbb, 0x37, 0xad, 0x2a, 0x90, 0x7c, 0x69, 0x91, 0x3e,
                                                              0x4a, 0x81, 0xc4, 0x1e, 0x65, 0x33, 0x63);
/* f0d4de7e-4a88-476c-9d9f-1937b0996cc0 */
static const ble_uuid128_t control_uuid = BLE_UUID128_INIT(0xc0, 0x6c, 0x99, 0xb0, 0x37, 0x19, 0x9f, 0x9d, 0x6c, 0x47,
                                                           0x88, 0x4a, 0x7e, 0xde, 0xd4, 0xf0);
/* 38663f1a-e711-4cac-b641-326b56404837 */
static const ble_uuid128_t status_uuid = BLE_UUID128_INIT(0x37, 0x48, 0x40, 0x56, 0x6b, 0x32, 0x41, 0xb6, 0xac, 0x4c,
                                                          0x11, 0xe7, 0x1a, 0x3f, 0x66, 0x38);
/* 00e4ca9e-ab14-41e4-8823-f9e70c7e91df */
static const ble_uuid128_t volume_uuid = BLE_UUID128_INIT(0xdf, 0x91, 0x7e, 0x0c, 0xe7, 0xf9, 0x23, 0x88, 0xe4, 0x41,
                                                          0x14, 0xab, 0x9e, 0xca, 0xe4, 0x00);
/* 2d410339-82b6-42aa-b34e-e2e01df8cc1a */
static const ble_uuid128_t psm_uuid = BLE_UUID128_INIT(0x1a, 0xcc, 0xf8, 0x1d, 0xe0, 0xe2, 0x4e, 0xb3, 0xaa, 0x42, 0xb6,
                                                       0x82, 0x39, 0x03, 0x41, 0x2d);

enum state {
    FREE,
    SETUP, /* connected; encryption, discovery and audio channel under way */
    READY,
    STARTING,
    STREAMING,
    STOPPING,
};

static const char *const state_names[] = {"free", "setup", "ready", "starting", "streaming", "stopping"};

enum deferred { ENCRYPT, OPEN_CHANNEL };

struct aid {
    enum state state;
    int64_t deadline; /* of SETUP, STARTING and STOPPING */
    uint16_t connection;
    enum asha_ear ear;
    uint16_t properties, control, status, status_cccd, volume, psm_handle;
    uint16_t psm;
    struct ble_l2cap_chan *channel;
    enum deferred deferred;
    int start_tries;

    int8_t volume_sent;
    int volume_age; /* ticks */

    G722_ENC_CTX *encoder;
    struct fade fade;
    uint8_t queue[QUEUE][ASHA_FRAME_BYTES];
    int first, waiting;
    bool blocked; /* NimBLE holds a frame until the aid returns credits */
    int64_t blocked_since;
    unsigned frames, blocks, skipped;
};

static struct aid aids[SLOTS];
static struct ble_npl_callout deferred_calls[SLOTS]; /* outside of struct aid, which is cleared at each release */
static struct ble_npl_callout housekeeping_call;
static SemaphoreHandle_t mutex;
static void (*notify_unblocked)(void);

static bool synced;
static bool connecting;
static bool scan_slow;
static int64_t pairing_until;
static ble_addr_t refused; /* aid of another set, met during this pairing */
static bool restart_wanted;
static uint8_t sequence;

static os_membuf_t channel_memory[OS_MEMPOOL_SIZE(COC_BUFFERS, COC_BLOCK)];
static struct os_mempool channel_pool;
static struct os_mbuf_pool channel_buffers;

static int on_gap(struct ble_gap_event *event, void *argument);
static int on_channel(struct ble_l2cap_event *event, void *argument);

/* ---- slots ---- */

static const char *ear_name(const struct aid *a)
{
    return a->ear == EAR_LEFT ? "left" : a->ear == EAR_RIGHT ? "right" : "aid";
}

static struct aid *by_connection(uint16_t connection)
{
    for (int i = 0; i < SLOTS; i++)
        if (aids[i].state != FREE && aids[i].connection == connection)
            return &aids[i];
    return NULL;
}

static int count(enum state state)
{
    int n = 0;
    for (int i = 0; i < SLOTS; i++)
        n += aids[i].state == state;
    return n;
}

static struct aid *free_slot(void)
{
    for (int i = 0; i < SLOTS; i++)
        if (aids[i].state == FREE)
            return &aids[i];
    return NULL;
}

static bool pairing(void)
{
    return esp_timer_get_time() < pairing_until;
}

static void set_state(struct aid *a, enum state state, int64_t limit)
{
    a->state = state;
    a->deadline = esp_timer_get_time() + limit;
}

static void release(struct aid *a)
{
    if (a->encoder)
        g722_encoder_destroy(a->encoder);
    memset(a, 0, sizeof *a);
    a->ear = EAR_UNKNOWN;
}

static void drop(struct aid *a, const char *why)
{
    ESP_LOGE(TAG, "%s: %s, disconnecting", ear_name(a), why);
    ble_gap_terminate(a->connection, BLE_ERR_REM_USER_CONN_TERM);
}

static void defer(struct aid *a, enum deferred what, uint32_t ms)
{
    a->deferred = what;
    ble_npl_callout_reset(&deferred_calls[a - aids], ble_npl_time_ms_to_ticks32(ms));
}

/* ---- commands to an aid ---- */

static void send_status(struct aid *a, bool other_connected)
{
    uint8_t command[] = {ASHA_OP_STATUS, other_connected};
    ble_gattc_write_no_rsp_flat(a->connection, a->control, command, sizeof command);
}

static void send_volume(struct aid *a, int8_t volume)
{
    if (ble_gattc_write_no_rsp_flat(a->connection, a->volume, &volume, 1) == 0) {
        a->volume_sent = volume;
        a->volume_age = 0;
    }
}

static int on_start_written(uint16_t connection, const struct ble_gatt_error *error, struct ble_gatt_attr *attribute,
                            void *argument)
{
    (void)attribute, (void)argument;
    if (error->status != 0)
        ESP_LOGE(TAG, "connection %u: START not written, status %d", connection, error->status);
    return 0;
}

static void start_stream(struct aid *a, bool with_other, int8_t volume)
{
    uint8_t command[ASHA_START_BYTES];
    if (++a->start_tries > START_TRIES) {
        drop(a, "START never accepted");
        set_state(a, SETUP, SETUP_US);
        return;
    }
    send_status(a, with_other);
    asha_start_command(command, volume, with_other);
    a->volume_sent = volume;
    set_state(a, STARTING, START_US);
    int outcome = ble_gattc_write_flat(a->connection, a->control, command, sizeof command, on_start_written, NULL);
    ESP_LOGI(TAG, "%s: START, volume %d, %s, rc=%d", ear_name(a), volume, with_other ? "with the other" : "alone",
             outcome);
}

static void stop_stream(struct aid *a)
{
    uint8_t command = ASHA_OP_STOP;
    int outcome = ble_gattc_write_no_rsp_flat(a->connection, a->control, &command, 1);
    ESP_LOGI(TAG, "%s: STOP, rc=%d", ear_name(a), outcome);
    set_state(a, STOPPING, STOP_US);
}

static void on_started(struct aid *a)
{
    if (count(STREAMING) == 0)
        sequence = 0;
    if (a->encoder)
        g722_encoder_destroy(a->encoder);
    a->encoder = g722_encoder_new(64000, 0);
    fade_start(&a->fade);
    a->first = a->waiting = 0;
    a->start_tries = 0;
    a->frames = a->blocks = a->skipped = 0;
    set_state(a, STREAMING, 0);
    ESP_LOGI(TAG, "%s: streaming", ear_name(a));
}

/* ---- audio ---- */

/* The aid's channel no longer returns credits: only a new channel does, and the connection must survive, as an aid
 * stops advertising some time after a disconnection. */
static void reopen_channel(struct aid *a, const char *why)
{
    ESP_LOGE(TAG, "%s: %s, reopening the audio channel", ear_name(a), why);
    stop_stream(a);
    set_state(a, SETUP, SETUP_US);
    if (a->channel)
        ble_l2cap_disconnect(a->channel);
}

static void send_waiting(struct aid *a)
{
    while (a->state == STREAMING && a->channel && a->waiting > 0 && !a->blocked) {
        struct os_mbuf *frame = os_mbuf_get_pkthdr(&channel_buffers, 0);
        if (frame == NULL)
            return;
        if (os_mbuf_append(frame, a->queue[a->first], ASHA_FRAME_BYTES) != 0) {
            os_mbuf_free_chain(frame);
            return;
        }
        int outcome = ble_l2cap_send(a->channel, frame);
        if (outcome == BLE_HS_EBUSY || outcome == BLE_HS_EBADDATA) { /* refused; any other error frees the frame */
            os_mbuf_free_chain(frame);
            return;
        }
        a->first = (a->first + 1) % QUEUE;
        a->waiting--;
        if (outcome == BLE_HS_ESTALLED) { /* accepted, sent when credits come back */
            a->blocked = true;
            a->blocked_since = esp_timer_get_time();
            a->blocks++;
        } else if (outcome != 0) {
            ESP_LOGE(TAG, "%s: frame lost, rc=%d", ear_name(a), outcome);
            a->skipped++;
            return;
        }
    }
}

/* A frame that cannot wait is skipped before the encoder, never after: G.722 codes differences, and the aid's decoder
 * must see every frame the encoder made. The sequence number tells the aid about the hole. */
static void queue_frame(struct aid *a, int16_t *pcm)
{
    if (a->waiting == QUEUE) {
        a->skipped++;
        return;
    }
    fade_apply(&a->fade, pcm, LINK_SAMPLES);
    uint8_t *frame = a->queue[(a->first + a->waiting) % QUEUE];
    frame[0] = sequence;
    g722_encode(a->encoder, pcm, LINK_SAMPLES, frame + 1);
    a->waiting++;
    a->frames++;
}

void asha_link_flush(void)
{
    LOCK();
    for (int i = 0; i < SLOTS; i++)
        send_waiting(&aids[i]);
    UNLOCK();
}

static void check_deadlines(int64_t now)
{
    for (int i = 0; i < SLOTS; i++) {
        struct aid *a = &aids[i];
        if (a->state == STREAMING && a->blocked && now - a->blocked_since > BLOCKED_US) {
            reopen_channel(a, "no credits for 1 s");
        } else if (a->state == STARTING && now > a->deadline) {
            ESP_LOGE(TAG, "%s: START not acknowledged", ear_name(a));
            set_state(a, READY, 0);
        } else if (a->state == STOPPING && now > a->deadline) {
            ESP_LOGW(TAG, "%s: STOP not acknowledged", ear_name(a));
            set_state(a, READY, 0);
        } else if (a->state == SETUP && now > a->deadline) {
            drop(a, "setup too long");
            set_state(a, SETUP, SETUP_US);
        }
    }
}

/* Starts and stops the streams. A change of the group waits for the end of the previous one. */
static void drive_streams(const struct link_block *block)
{
    if (count(STOPPING) > 0)
        return;
    int running = count(STARTING) + count(STREAMING), ready = count(READY);
    if (running > 0 && (!block->stream || restart_wanted)) {
        restart_wanted = false;
        for (int i = 0; i < SLOTS; i++)
            if (aids[i].state == STARTING || aids[i].state == STREAMING)
                stop_stream(&aids[i]);
        return;
    }
    restart_wanted = false;
    if (!block->stream || ready == 0)
        return;
    for (int i = 0; i < SLOTS; i++) {
        struct aid *a = &aids[i];
        if (a->state == STREAMING) /* the other joins without a hole in this one */
            send_status(a, true);
        else if (a->state == READY)
            start_stream(a, running + ready > 1, block->volume[a->ear == EAR_RIGHT]);
    }
}

void asha_link_tick(const struct link_block *block)
{
    LOCK();
    check_deadlines(esp_timer_get_time());
    drive_streams(block);
    for (int i = 0; i < SLOTS; i++) {
        struct aid *a = &aids[i];
        int channel = a->ear == EAR_RIGHT;
        if (a->state == STREAMING) {
            queue_frame(a, block->pcm[channel]);
            send_waiting(a);
        }
        if ((a->state == READY || a->state == STREAMING) && ++a->volume_age >= VOLUME_TICKS &&
            a->volume_sent != block->volume[channel])
            send_volume(a, block->volume[channel]);
    }
    sequence++;
    UNLOCK();
}

/* ---- setup of a connected aid ---- */

static int on_notifications_on(uint16_t connection, const struct ble_gatt_error *error,
                               struct ble_gatt_attr *attribute, void *argument)
{
    (void)attribute, (void)argument;
    LOCK();
    struct aid *a = by_connection(connection);
    if (a && error->status != 0) {
        drop(a, "status notifications refused");
    } else if (a) {
        send_volume(a, ASHA_VOLUME_MIN);
        set_state(a, READY, 0);
        ESP_LOGI(TAG, "%s: ready", ear_name(a));
    }
    UNLOCK();
    return 0;
}

static void open_channel(struct aid *a)
{
    struct os_mbuf *receive = os_mbuf_get_pkthdr(&channel_buffers, 0);
    int outcome = receive ? ble_l2cap_connect(a->connection, a->psm, COC_MTU, receive, on_channel, a) : BLE_HS_ENOMEM;
    if (outcome != 0) {
        ESP_LOGE(TAG, "%s: audio channel, rc=%d", ear_name(a), outcome);
        if (receive)
            os_mbuf_free_chain(receive);
        drop(a, "audio channel not opened");
    }
}

static int on_psm(uint16_t connection, const struct ble_gatt_error *error, struct ble_gatt_attr *attribute,
                  void *argument)
{
    (void)argument;
    uint8_t value[2];
    LOCK();
    struct aid *a = by_connection(connection);
    if (a && (error->status != 0 || ble_hs_mbuf_to_flat(attribute->om, value, sizeof value, NULL) != 0 ||
              OS_MBUF_PKTLEN(attribute->om) < 2)) {
        drop(a, "audio channel number not read");
    } else if (a) {
        a->psm = (uint16_t)(value[0] | value[1] << 8);
        open_channel(a);
    }
    UNLOCK();
    return 0;
}

/* The aid must belong to the known set, or be the first of a new one. */
static bool accept(struct aid *a, const struct asha_properties *p)
{
    uint8_t known[ASHA_ID_BYTES];
    if (settings_set_id(known)) {
        if (memcmp(known, p->id, sizeof known) != 0) {
            struct ble_gap_conn_desc connection;
            if (ble_gap_conn_find(a->connection, &connection) == 0) {
                refused = connection.peer_id_addr;
                ble_store_util_delete_peer(&connection.peer_id_addr);
            }
            drop(a, "belongs to another set");
            return false;
        }
    } else {
        settings_store_set_id(p->id);
    }
    for (int i = 0; i < SLOTS; i++) {
        if (&aids[i] != a && aids[i].state != FREE && aids[i].ear == p->ear) {
            drop(a, "this side is already connected");
            return false;
        }
    }
    a->ear = p->ear;
    return true;
}

static int on_properties(uint16_t connection, const struct ble_gatt_error *error, struct ble_gatt_attr *attribute,
                         void *argument)
{
    (void)argument;
    uint8_t value[17];
    uint16_t length = 0;
    struct asha_properties p;
    LOCK();
    struct aid *a = by_connection(connection);
    if (a == NULL) {
        UNLOCK();
        return 0;
    }
    if (error->status == 0)
        ble_hs_mbuf_to_flat(attribute->om, value, sizeof value, &length);
    if (error->status != 0 || !asha_properties_parse(value, length, &p)) {
        ESP_LOGE(TAG, "properties: status %d, %u bytes", error->status, length);
        drop(a, "properties not read");
    } else if (accept(a, &p)) {
        ESP_LOGI(TAG, "%s: ASHA version %d, %s, render delay %u ms, G.722 %s", ear_name(a), p.version,
                 p.binaural ? "one of two" : "single", p.render_delay_ms, p.g722_16k ? "yes" : "no");
        if (ble_gattc_read(connection, a->psm_handle, on_psm, NULL) != 0)
            drop(a, "audio channel number not read");
    }
    UNLOCK();
    return 0;
}

static uint16_t value_handle(const struct peer *peer, const ble_uuid128_t *uuid)
{
    const struct peer_chr *found = peer_chr_find_uuid(peer, &service_uuid.u, &uuid->u);
    return found ? found->chr.val_handle : 0;
}

static void on_discovered(const struct peer *peer, int status, void *argument)
{
    (void)argument;
    LOCK();
    struct aid *a = by_connection(peer->conn_handle);
    if (a) {
        a->properties = value_handle(peer, &properties_uuid);
        a->control = value_handle(peer, &control_uuid);
        a->status = value_handle(peer, &status_uuid);
        a->volume = value_handle(peer, &volume_uuid);
        a->psm_handle = value_handle(peer, &psm_uuid);
        const struct peer_dsc *cccd = peer_dsc_find_uuid(peer, &service_uuid.u, &status_uuid.u, &cccd_uuid.u);
        a->status_cccd = cccd ? cccd->dsc.handle : 0;
        ESP_LOGI(TAG, "discovery: status %d, handles %u %u %u/%u %u %u", status, a->properties, a->control, a->status,
                 a->status_cccd, a->volume, a->psm_handle);
        if (!a->properties || !a->control || !a->status || !a->status_cccd || !a->volume || !a->psm_handle)
            drop(a, "ASHA service incomplete");
        else if (ble_gattc_read(a->connection, a->properties, on_properties, NULL) != 0)
            drop(a, "properties not read");
    }
    UNLOCK();
}

/* Called once per value, then once with an error or "done": the discovery follows that last call. Oticon aids refuse
 * other reads until a bonded central has read the database hash. */
static int on_database_hash(uint16_t connection, const struct ble_gatt_error *error, struct ble_gatt_attr *attribute,
                            void *argument)
{
    (void)attribute, (void)argument;
    if (error->status == 0)
        return 0;
    LOCK();
    struct aid *a = by_connection(connection);
    if (a && peer_disc_svc_by_uuid(connection, &service_uuid.u, on_discovered, NULL) != 0)
        drop(a, "discovery not started");
    UNLOCK();
    return 0;
}

static int on_channel(struct ble_l2cap_event *event, void *argument)
{
    struct aid *a = argument;
    LOCK();
    switch (event->type) {
    case BLE_L2CAP_EVENT_COC_CONNECTED:
        if (a->state == FREE)
            break;
        if (event->connect.status != 0) {
            ESP_LOGE(TAG, "%s: audio channel refused, status %d", ear_name(a), event->connect.status);
            drop(a, "audio channel refused");
            break;
        }
        a->channel = event->connect.chan;
        a->blocked = false;
        struct ble_l2cap_chan_info information;
        if (ble_l2cap_get_chan_info(a->channel, &information) == 0)
            ESP_LOGI(TAG, "%s: audio channel open, MTU %u, MPS %u", ear_name(a), information.peer_coc_mtu,
                     information.peer_l2cap_mtu);
        static const uint8_t notifications_on[2] = {1, 0};
        if (ble_gattc_write_flat(a->connection, a->status_cccd, notifications_on, sizeof notifications_on,
                                 on_notifications_on, NULL) != 0)
            drop(a, "status notifications not requested");
        break;
    case BLE_L2CAP_EVENT_COC_DISCONNECTED:
        a->channel = NULL;
        a->blocked = false;
        if (a->state != FREE) { /* reopened later: NimBLE has not released this channel yet */
            ESP_LOGW(TAG, "%s: audio channel closed", ear_name(a));
            set_state(a, SETUP, SETUP_US);
            defer(a, OPEN_CHANNEL, 0);
        }
        break;
    case BLE_L2CAP_EVENT_COC_TX_UNSTALLED:
        a->blocked = false;
        notify_unblocked();
        break;
    default:
        break;
    }
    UNLOCK();
    return 0;
}

static void on_deferred(struct ble_npl_event *event)
{
    struct aid *a = ble_npl_event_get_arg(event);
    LOCK();
    if (a->state == SETUP && a->deferred == OPEN_CHANNEL && a->channel == NULL) {
        open_channel(a);
    } else if (a->state == SETUP && a->deferred == ENCRYPT) {
        int outcome = ble_gap_security_initiate(a->connection);
        if (outcome != 0) {
            ESP_LOGE(TAG, "encryption, rc=%d", outcome);
            drop(a, "encryption not started");
        }
    }
    UNLOCK();
}

/* ---- search and connection ---- */

/* The controller reports a bonded aid, whose address changes, under its identity address. */
static ble_addr_t identity(ble_addr_t address)
{
    if (address.type == BLE_ADDR_PUBLIC_ID)
        address.type = BLE_ADDR_PUBLIC;
    else if (address.type == BLE_ADDR_RANDOM_ID)
        address.type = BLE_ADDR_RANDOM;
    return address;
}

static bool bonded(const ble_addr_t *address)
{
    struct ble_store_key_sec key = {.peer_addr = *address};
    struct ble_store_value_sec value;
    return ble_store_read_peer_sec(&key, &value) == 0;
}

static bool wanted(const struct ble_gap_disc_desc *seen)
{
    if (seen->event_type != BLE_HCI_ADV_RPT_EVTYPE_ADV_IND && seen->event_type != BLE_HCI_ADV_RPT_EVTYPE_DIR_IND &&
        seen->event_type != BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP)
        return false;
    ble_addr_t address = identity(seen->addr);
    struct ble_gap_conn_desc connection;
    if (ble_gap_conn_find_by_addr(&address, &connection) == 0)
        return false;
    if (bonded(&address))
        return true;

    struct asha_advert advert;
    uint8_t known[ASHA_ID_BYTES];
    if (!asha_advert_parse(seen->data, seen->length_data, &advert))
        return false;
    bool has_set = settings_set_id(known);
    if (advert.has_id) {
        for (int i = 0; i < SLOTS; i++)
            if (aids[i].state != FREE && aids[i].ear == advert.ear)
                return false;
        if (has_set)
            return asha_short_id_matches(advert.short_id, known);
    }
    if (!pairing())
        return false;
    static int64_t last_log;
    int64_t now = esp_timer_get_time();
    if (now - last_log > SECOND) {
        last_log = now;
        ESP_LOGI(TAG, "hearing aid seen: %s%s%s, %d dBm%s", advert.asha ? "ASHA " : "", advert.mfi ? "MFi " : "",
                 advert.ear == EAR_LEFT ? "left" : advert.ear == EAR_RIGHT ? "right" : "side unknown", seen->rssi,
                 seen->rssi < PAIRING_RSSI ? ", too far to pair" : "");
    }
    return seen->rssi >= PAIRING_RSSI && ble_addr_cmp(&address, &refused) != 0;
}

static void connect(const struct ble_gap_disc_desc *seen)
{
    static const struct ble_gap_conn_params parameters = {
        .scan_itvl = 16,
        .scan_window = 16,
        .itvl_min = INTERVAL,
        .itvl_max = INTERVAL,
        .latency = LATENCY,
        .supervision_timeout = SUPERVISION,
        .min_ce_len = EVENT_LENGTH,
        .max_ce_len = EVENT_LENGTH,
    };
    uint8_t own_type;
    int outcome = ble_gap_disc_cancel();
    if (outcome == 0 || outcome == BLE_HS_EALREADY)
        outcome = ble_hs_id_infer_auto(0, &own_type);
    if (outcome == 0)
        outcome = ble_gap_connect(own_type, &seen->addr, 10000, &parameters, on_gap, NULL);
    ESP_LOGI(TAG, "connecting, %d dBm, rc=%d", seen->rssi, outcome);
    connecting = outcome == 0;
}

/* Scans while an aid is missing, slowly when the other one is streaming: the radio is shared. */
static void search(void)
{
    int bonds = 0;
    ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &bonds);
    bool missing = free_slot() && (pairing() || bonds > SLOTS - count(FREE));
    bool scanning = ble_gap_disc_active();
    if (!synced || connecting || count(SETUP) > 0 || !missing) {
        if (scanning && !missing)
            ble_gap_disc_cancel();
        return;
    }
    bool slow = !pairing() && count(STREAMING) > 0;
    if (scanning && slow == scan_slow)
        return;
    if (scanning)
        ble_gap_disc_cancel();
    /* Repeated reports are kept: the controller could drop the one that carries the ASHA data. */
    struct ble_gap_disc_params parameters = {.itvl = slow ? 800 : 160, .window = slow ? 48 : 80}; /* 0.625 ms */
    uint8_t own_type;
    int outcome = ble_hs_id_infer_auto(0, &own_type);
    if (outcome == 0)
        outcome = ble_gap_disc(own_type, BLE_HS_FOREVER, &parameters, on_gap, NULL);
    scan_slow = slow;
    ESP_LOGI(TAG, "searching%s, rc=%d", slow ? " slowly" : "", outcome);
}

static void on_housekeeping(struct ble_npl_event *event)
{
    (void)event;
    LOCK();
    if (pairing_until && (!pairing() || count(READY) + count(STREAMING) == SLOTS)) {
        ESP_LOGI(TAG, "pairing closed");
        pairing_until = 0;
        memset(&refused, 0, sizeof refused);
    }
    search();
    UNLOCK();
    ble_npl_callout_reset(&housekeeping_call, ble_npl_time_ms_to_ticks32(HOUSEKEEPING_MS));
}

static void on_connected(uint16_t connection)
{
    struct aid *a = free_slot();
    if (a == NULL || peer_add(connection) != 0) {
        ble_gap_terminate(connection, BLE_ERR_REM_USER_CONN_TERM);
        return;
    }
    release(a);
    a->connection = connection;
    a->volume_sent = ASHA_VOLUME_MIN;
    set_state(a, SETUP, SETUP_US);
    int phy = ble_gap_set_prefered_le_phy(connection, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
    int length = ble_gap_set_data_len(connection, 251, 2120);
    ESP_LOGI(TAG, "connected; 2M rc=%d, long packets rc=%d", phy, length);
    defer(a, ENCRYPT, ENCRYPTION_DELAY_MS);
}

static void on_encrypted(struct aid *a, int status)
{
    if (status != 0) {
        ESP_LOGE(TAG, "encryption failed, status %d", status);
        struct ble_gap_conn_desc connection;
        /* An aid reset since its pairing no longer knows this board: the next attempt pairs again. */
        if (pairing() && ble_gap_conn_find(a->connection, &connection) == 0)
            ble_store_util_delete_peer(&connection.peer_id_addr);
        drop(a, "not encrypted");
        return;
    }
    ESP_LOGI(TAG, "encrypted");
    if (ble_gattc_read_by_uuid(a->connection, 1, 0xFFFF, &database_hash_uuid.u, on_database_hash, NULL) != 0)
        drop(a, "discovery not started");
}

static void on_audio_status(struct aid *a, struct os_mbuf *value)
{
    uint8_t status = 0xFF;
    ble_hs_mbuf_to_flat(value, &status, 1, NULL);
    if (a->state == STARTING && status == 0) {
        on_started(a);
    } else if (a->state == STOPPING) {
        set_state(a, READY, 0);
    } else {
        ESP_LOGW(TAG, "%s: audio status %d while %s", ear_name(a), (int8_t)status, state_names[a->state]);
        if (a->state == STARTING)
            set_state(a, READY, 0);
    }
}

static void on_disconnected(uint16_t connection, int reason)
{
    peer_delete(connection);
    struct aid *a = by_connection(connection);
    if (a == NULL) {
        connecting = false;
        return;
    }
    ESP_LOGW(TAG, "%s: disconnected, reason 0x%x", ear_name(a), reason & 0xFF);
    ble_npl_callout_stop(&deferred_calls[a - aids]);
    release(a);
    for (int i = 0; i < SLOTS; i++) {
        if (aids[i].state >= READY)
            send_status(&aids[i], false);
        /* The remaining aid goes silent unless its stream starts again, alone. */
        if (aids[i].state == STARTING || aids[i].state == STREAMING)
            restart_wanted = true;
    }
}

static int handle_gap(struct ble_gap_event *event)
{
    struct ble_gap_conn_desc connection;
    struct aid *a;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        if (!connecting && free_slot() && count(SETUP) == 0 && wanted(&event->disc))
            connect(&event->disc);
        return 0;
    case BLE_GAP_EVENT_CONNECT:
        connecting = false;
        if (event->connect.status == 0)
            on_connected(event->connect.conn_handle);
        else
            ESP_LOGW(TAG, "not connected, status %d", event->connect.status);
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        on_disconnected(event->disconnect.conn.conn_handle, event->disconnect.reason);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        a = by_connection(event->enc_change.conn_handle);
        if (a)
            on_encrypted(a, event->enc_change.status);
        return 0;
    case BLE_GAP_EVENT_NOTIFY_RX:
        a = by_connection(event->notify_rx.conn_handle);
        if (a && event->notify_rx.attr_handle == a->status)
            on_audio_status(a, event->notify_rx.om);
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &connection) == 0)
            ble_store_util_delete_peer(&connection.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_CONN_UPDATE_REQ: /* the audio needs this interval, whatever the aid prefers */
        event->conn_update_req.self_params->itvl_min = INTERVAL;
        event->conn_update_req.self_params->itvl_max = INTERVAL;
        event->conn_update_req.self_params->latency = LATENCY;
        return 0;
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ:
        return event->conn_update_req.peer_params->itvl_min <= INTERVAL &&
                       event->conn_update_req.peer_params->itvl_max >= INTERVAL
                   ? 0
                   : BLE_ERR_CONN_PARMS;
    case BLE_GAP_EVENT_CONN_UPDATE:
        if (ble_gap_conn_find(event->conn_update.conn_handle, &connection) == 0)
            ESP_LOGI(TAG, "connection %u: interval %u x 1.25 ms, latency %u, status %d", connection.conn_handle,
                     connection.conn_itvl, connection.conn_latency, event->conn_update.status);
        return 0;
    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
        ESP_LOGI(TAG, "connection %u: PHY %uM/%uM, status %d", event->phy_updated.conn_handle,
                 event->phy_updated.tx_phy, event->phy_updated.rx_phy, event->phy_updated.status);
        return 0;
    default:
        return 0;
    }
}

static int on_gap(struct ble_gap_event *event, void *argument)
{
    (void)argument;
    LOCK();
    int outcome = handle_gap(event);
    UNLOCK();
    return outcome;
}

/* ---- commands of the user ---- */

void asha_link_pair(void)
{
    LOCK();
    pairing_until = esp_timer_get_time() + PAIRING_US;
    ESP_LOGI(TAG, "pairing open for 3 minutes: restart the aids close to the board");
    UNLOCK();
}

void asha_link_forget(void)
{
    LOCK();
    for (int i = 0; i < SLOTS; i++)
        if (aids[i].state != FREE)
            ble_gap_terminate(aids[i].connection, BLE_ERR_REM_USER_CONN_TERM);
    ble_store_clear();
    settings_store_set_id(NULL);
    ESP_LOGI(TAG, "aids forgotten");
    UNLOCK();
}

void asha_link_restart_stream(void)
{
    LOCK();
    restart_wanted = true;
    UNLOCK();
}

bool asha_link_streaming(void)
{
    LOCK();
    bool streaming = count(STREAMING) > 0;
    UNLOCK();
    return streaming;
}

void asha_link_status(void)
{
    struct aid copy[SLOTS];
    int bonds = 0;
    LOCK();
    memcpy(copy, aids, sizeof copy);
    UNLOCK();
    ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &bonds);
    console_printf("bluetooth: %d paired, pairing %s\n", bonds, pairing() ? "open" : "closed");
    for (int i = 0; i < SLOTS; i++) {
        if (copy[i].state == FREE)
            continue;
        int8_t rssi = 0;
        ble_gap_conn_rssi(copy[i].connection, &rssi);
        console_printf("%s: %s, %d dBm, volume %d, frames %u, waits %u, skipped %u\n", ear_name(&copy[i]),
                       state_names[copy[i].state], rssi, copy[i].volume_sent, copy[i].frames, copy[i].blocks,
                       copy[i].skipped);
    }
}

/* ---- startup ---- */

static void on_sync(void)
{
    ESP_ERROR_CHECK(ble_hs_util_ensure_addr(0));
    LOCK();
    synced = true;
    UNLOCK();
}

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "controller reset, reason %d", reason);
    LOCK();
    synced = false;
    connecting = false;
    UNLOCK();
}

static void host_task(void *argument)
{
    (void)argument;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void asha_link_start(void (*unblocked)(void))
{
    notify_unblocked = unblocked;
    mutex = xSemaphoreCreateRecursiveMutex();
    for (int i = 0; i < SLOTS; i++)
        release(&aids[i]);
    ESP_ERROR_CHECK(nimble_port_init());
    for (int i = 0; i < SLOTS; i++)
        ble_npl_callout_init(&deferred_calls[i], nimble_port_get_dflt_eventq(), on_deferred, &aids[i]);
    ble_npl_callout_init(&housekeeping_call, nimble_port_get_dflt_eventq(), on_housekeeping, NULL);

    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    /* The identity key recognizes an aid whose address has changed. */
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ESP_ERROR_CHECK(os_mempool_init(&channel_pool, COC_BUFFERS, COC_BLOCK, channel_memory, "asha"));
    ESP_ERROR_CHECK(os_mbuf_pool_init(&channel_buffers, &channel_pool, COC_BLOCK, COC_BUFFERS));
#if MYNEWT_VAL(BLE_INCL_SVC_DISCOVERY) || MYNEWT_VAL(BLE_GATT_CACHING_INCLUDE_SERVICES)
    ESP_ERROR_CHECK(peer_init(MYNEWT_VAL(BLE_MAX_CONNECTIONS), 20, 8, 120, 60));
#else
    ESP_ERROR_CHECK(peer_init(MYNEWT_VAL(BLE_MAX_CONNECTIONS), 20, 120, 60));
#endif
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    ble_npl_callout_reset(&housekeeping_call, ble_npl_time_ms_to_ticks32(HOUSEKEEPING_MS));
}
