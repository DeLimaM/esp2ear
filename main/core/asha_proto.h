/* ASHA (Audio Streaming for Hearing Aids) wire formats: advertisements, properties, commands. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ASHA_ID_BYTES 8
#define ASHA_SHORT_ID_BYTES 4
#define ASHA_G722_BYTES 160                   /* 20 ms at 64 kbit/s */
#define ASHA_FRAME_BYTES (1 + ASHA_G722_BYTES) /* sequence number, then the audio */
#define ASHA_START_BYTES 5
#define ASHA_VOLUME_MUTE (-128)
#define ASHA_VOLUME_MIN (-127) /* one step is 0.375 dB */

enum { ASHA_OP_START = 1, ASHA_OP_STOP = 2, ASHA_OP_STATUS = 3 };

enum asha_ear { EAR_UNKNOWN = -1, EAR_LEFT = 0, EAR_RIGHT = 1 };

struct asha_advert {
    bool asha;   /* announces the ASHA service (0xFDF0) */
    bool mfi;    /* announces Apple's hearing aid service: some ASHA aids announce only that one */
    bool has_id; /* ear and short_id are valid */
    enum asha_ear ear;
    uint8_t short_id[ASHA_SHORT_ID_BYTES];
};

/* Reads one advertising or scan response payload; true when it comes from a hearing aid. */
bool asha_advert_parse(const uint8_t *data, size_t length, struct asha_advert *out);

struct asha_properties {
    uint8_t version;
    enum asha_ear ear;
    bool binaural;
    uint8_t id[ASHA_ID_BYTES]; /* shared by the two aids of a set */
    uint16_t render_delay_ms;
    bool g722_16k;
};

/* Reads the ReadOnlyProperties characteristic; false when it is too short. */
bool asha_properties_parse(const uint8_t *data, size_t length, struct asha_properties *out);

/* The advertised short id is the most significant half of the set's id. */
bool asha_short_id_matches(const uint8_t short_id[ASHA_SHORT_ID_BYTES], const uint8_t id[ASHA_ID_BYTES]);

void asha_start_command(uint8_t out[ASHA_START_BYTES], int8_t volume, bool other_streaming);

/* Host volume (1/256 dB, 0 = full) to an ASHA volume, where full scale is `ceiling`. */
int8_t asha_volume(int16_t host, bool mute, int8_t ceiling);
