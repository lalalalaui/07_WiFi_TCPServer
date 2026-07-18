#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool light_on;
    bool ac_power_on;
    uint8_t fan_level;
} room_state_snapshot_t;

void room_state_init(void);
bool room_state_apply_event(const char *device, const char *state);
void room_state_get(room_state_snapshot_t *snapshot);
