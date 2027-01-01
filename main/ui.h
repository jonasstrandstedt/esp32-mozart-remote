// The touch interface. LVGL only, so it can be previewed on a PC (tools/preview).
// Every function must be called with the LVGL lock held.
#pragma once
#include "device.h"
#include "player.h"

typedef struct {
    void (*play)(bool play);
    void (*skip)(bool forward);
    void (*volume)(int level);
    void (*mute)(bool mute);
    void (*preset)(int slot); // 1-4
    void (*find_devices)(void); // answered with ui_show_devices
    void (*choose)(const device_t *device);
    void (*accent)(int index); // the user chose another accent color; to be saved
    void (*find_peers)(void); // the list of products to link is open; answered with ui_show_player
    void (*link)(int peer, bool linked); // an index in player_t.peers
    void (*leave)(void);      // stop playing along with player_t.leader
} ui_actions_t;

void ui_init(const ui_actions_t *actions);
void ui_set_accent(int index);                              // a saved choice
void ui_set_landscape(bool landscape);                      // after the display has rotated
void ui_show_player(const player_t *player);                 // also hides status/setup screens
void ui_show_status(const char *text, const char *hint);     // full screen with a spinner
void ui_show_setup(const char *ssid, const char *password);  // full screen with QR code

// The list of devices, on top of everything else. The current one has a dot, and choosing it just
// closes the list. With no current device ("") the list shows even if nobody asked for it.
void ui_show_device_search(void);
void ui_show_devices(const device_t *list, int count, const char *current);

// While nobody uses the remote: the song in large letters while music plays, or a dark screen with a
// short animation that invites to play something.
#define UI_INVITE_MS 10000
void ui_show_saver(void);
void ui_show_dark(void);
void ui_show_invite(void); // while dark
void ui_woke(void);        // back to normal

void ui_toast(const char *text);                             // short notice over the player
