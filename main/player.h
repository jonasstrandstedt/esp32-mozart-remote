// What the remote knows about the Core, and how to read it from the Core's JSON.
// No hardware or ESP-IDF code here, so it also builds on a PC (tools/preview).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define PRESET_COUNT 4
#define PEERS_MAX 8
#define ART_MAX 384

// Another product, which can play along with this one.
typedef struct {
    char name[48];
    char jid[72];        // its Beolink address
    char address[16];    // IPv4
    int volume;          // 0-100, or -1 = not known; only kept while linked
    bool linked;         // plays along (or is about to)
    bool waiting;        // to be linked once the music plays; set by main.c
} peer_t;

typedef struct {
    char title[128];
    char artist[96];
    char source[48];
    char art[ART_MAX];   // address of a picture of the cover, or ""
    bool playing;
    bool muted;
    int volume;          // 0-100
    int progress;        // seconds
    int duration;        // seconds, 0 = unknown (radio)
    char presets[PRESET_COUNT][48]; // "" = empty slot
    char leader[48];     // the product this one plays along with, or ""
    peer_t peers[PEERS_MAX];
    int peer_count;
    char link_error[16]; // why the latest linking failed, until main.c has shown it
} player_t;

// Apply one WebSocket notification. Returns true if anything shown may have changed.
bool player_apply_event(player_t *p, const char *json, size_t len);

// Apply the reply of GET /api/v1/setup/presets.
bool player_apply_presets(player_t *p, const char *json, size_t len);

// Apply the replies of GET /api/v1/beolink/peers and /api/v1/beolink/listeners.
bool player_apply_peers(player_t *p, const char *peers, const char *listeners);
