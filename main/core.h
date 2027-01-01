// Talks to a B&O Mozart product ("the Core", though it can be any of them): finds it with mDNS,
// follows its notifications, sends commands.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "device.h"

typedef struct {
    void (*searching)(void);                          // no connection; looking for the device
    void (*connected)(void);
    void (*presets)(const char *json, size_t len);
    void (*peers)(const char *peers, const char *listeners); // who can play along, and who does
    void (*level)(const char *address, int level);    // the volume of another product
    void (*event)(const char *json, size_t len);      // one notification
    void (*command_failed)(void);
    // The result of core_scan, or (current = "") several devices and none chosen yet.
    void (*devices)(const device_t *list, int count, const char *current);
    void (*switched)(void);                           // forget what the previous device told us
} core_callbacks_t;

void core_start(const core_callbacks_t *callbacks);

// These only queue the command, so they are safe to call from the UI.
void core_play(bool play);
void core_skip(bool forward);
void core_volume(int level);
void core_mute(bool mute);
void core_preset(int slot);
void core_scan(void);
void core_find_peers(void);                       // answered with the peers callback
void core_read_level(const char *address);        // answered with the level callback
// Change another product's volume by so many steps, counted from what it was at the start.
void core_shift(const char *address, int steps, bool start, bool unmute);
void core_link(const char *jid, bool linked);     // only works while music plays
void core_leave(void);                            // stop playing along with another product

// Switch to another device and remember it. Returns false if it is the current one.
bool core_choose(const device_t *device);
