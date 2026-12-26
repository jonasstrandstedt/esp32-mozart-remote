// What the remote knows about the Core, and how to read it from the Core's JSON.
// No hardware or ESP-IDF code here, so it also builds on a PC (tools/preview).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define PRESET_COUNT 4

typedef struct {
    char title[128];
    char artist[96];
    char source[48];
    bool playing;
    bool muted;
    int volume;          // 0-100
    int progress;        // seconds
    int duration;        // seconds, 0 = unknown (radio)
    char presets[PRESET_COUNT][48]; // "" = empty slot
} player_t;

// Apply one WebSocket notification. Returns true if anything shown may have changed.
bool player_apply_event(player_t *p, const char *json, size_t len);

// Apply the reply of GET /api/v1/setup/presets.
bool player_apply_presets(player_t *p, const char *json, size_t len);
