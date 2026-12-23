/* What survives a power cut, next to the Bluetooth bonds. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "asha_proto.h"

void settings_load(void);
/* The set of aids this board belongs to: false when none is known. */
bool settings_set_id(uint8_t id[ASHA_ID_BYTES]);
void settings_store_set_id(const uint8_t id[ASHA_ID_BYTES]); /* NULL to forget it */
/* ASHA volume sent to the aids when the computer's volume is at full scale. */
int8_t settings_level(void);
void settings_set_level(int8_t level);
