#include "asha_proto.h"

#include <string.h>

enum {
    AD_UUID16_SOME = 0x02,
    AD_UUID16_ALL = 0x03,
    AD_UUID128_SOME = 0x06,
    AD_UUID128_ALL = 0x07,
    AD_SERVICE_DATA16 = 0x16,
};

/* 0xFDF0, little endian */
static const uint8_t asha_uuid[2] = {0xF0, 0xFD};
/* 7d74f4bd-c74a-4431-862c-cce884371592, little endian */
static const uint8_t mfi_uuid[16] = {0x92, 0x15, 0x37, 0x84, 0xe8, 0xcc, 0x2c, 0x86,
                                     0x31, 0x44, 0x4a, 0xc7, 0xbd, 0xf4, 0x74, 0x7d};

static bool list_has(const uint8_t *list, size_t length, const uint8_t *uuid, size_t size)
{
    for (size_t at = 0; at + size <= length; at += size)
        if (memcmp(list + at, uuid, size) == 0)
            return true;
    return false;
}

bool asha_advert_parse(const uint8_t *data, size_t length, struct asha_advert *out)
{
    memset(out, 0, sizeof *out);
    out->ear = EAR_UNKNOWN;
    for (size_t at = 0; at < length;) {
        size_t size = data[at];
        if (size == 0 || at + 1 + size > length)
            break;
        uint8_t type = data[at + 1];
        const uint8_t *value = data + at + 2;
        size_t count = size - 1;
        switch (type) {
        case AD_UUID16_SOME:
        case AD_UUID16_ALL:
            out->asha |= list_has(value, count, asha_uuid, sizeof asha_uuid);
            break;
        case AD_UUID128_SOME:
        case AD_UUID128_ALL:
            out->mfi |= list_has(value, count, mfi_uuid, sizeof mfi_uuid);
            break;
        case AD_SERVICE_DATA16:
            if (count < 2 || memcmp(value, asha_uuid, 2) != 0)
                break;
            out->asha = true;
            if (count >= 4 + ASHA_SHORT_ID_BYTES) { /* UUID, version, capabilities, short id */
                out->has_id = true;
                out->ear = value[3] & 1 ? EAR_RIGHT : EAR_LEFT;
                memcpy(out->short_id, value + 4, ASHA_SHORT_ID_BYTES);
            }
            break;
        default:
            break;
        }
        at += 1 + size;
    }
    return out->asha || out->mfi;
}

bool asha_properties_parse(const uint8_t *data, size_t length, struct asha_properties *out)
{
    if (length < 17)
        return false;
    out->version = data[0];
    out->ear = data[1] & 1 ? EAR_RIGHT : EAR_LEFT;
    out->binaural = data[1] & 2;
    memcpy(out->id, data + 2, ASHA_ID_BYTES);
    out->render_delay_ms = (uint16_t)(data[11] | data[12] << 8);
    out->g722_16k = data[15] & 2;
    return true;
}

bool asha_short_id_matches(const uint8_t short_id[ASHA_SHORT_ID_BYTES], const uint8_t id[ASHA_ID_BYTES])
{
    return memcmp(short_id, id + ASHA_ID_BYTES - ASHA_SHORT_ID_BYTES, ASHA_SHORT_ID_BYTES) == 0;
}

void asha_start_command(uint8_t out[ASHA_START_BYTES], int8_t volume, bool other_streaming)
{
    out[0] = ASHA_OP_START;
    out[1] = 1; /* G.722 at 16 kHz */
    out[2] = 3; /* media */
    out[3] = (uint8_t)volume;
    out[4] = other_streaming;
}

int8_t asha_volume(int16_t host, bool mute, int8_t ceiling)
{
    if (mute)
        return ASHA_VOLUME_MUTE;
    int code = (host > 0 ? 0 : host) / 96 + (ceiling > 0 ? 0 : ceiling); /* 96/256 dB per step */
    return (int8_t)(code < ASHA_VOLUME_MIN ? ASHA_VOLUME_MIN : code);
}
