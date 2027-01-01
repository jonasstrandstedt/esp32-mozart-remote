// The touch interface. LVGL only, so it can be previewed on a PC (tools/preview).
// Every function must be called with the LVGL lock held.
#pragma once
#include <stdint.h>

#include "device.h"
#include "player.h"

#define UI_ALL_LINKED -1

typedef struct {
    void (*play)(bool play);
    void (*skip)(bool forward);
    void (*volume)(int level);
    void (*mute)(bool mute);
    void (*preset)(int slot); // 1-4
    void (*find_devices)(void); // answered with ui_show_devices
    void (*choose)(const device_t *device);
    void (*accent)(int index); // the user chose another accent color; to be saved
    void (*find_peers)(void); // wanted now and then while linking; answered with ui_show_player
    void (*link)(int peer, bool linked); // an index in player_t.peers
    void (*leave)(void);      // stop playing along with player_t.leader
    // Change the volume of one linked product, or of all, by so many steps since the drag started.
    void (*shift)(int peer, int steps, bool start);
    void (*covers)(bool on); // the user wants covers or not; to be saved
} ui_actions_t;

void ui_init(const ui_actions_t *actions);
void ui_set_accent(int index);                              // a saved choice
void ui_set_covers(bool on);                                 // the same; on if never called
void ui_set_landscape(bool landscape);                      // after the display has rotated
void ui_show_player(const player_t *player);                 // also hides status/setup screens
void ui_show_status(const char *text, const char *hint);     // full screen with a spinner
// Full screen with QR code, and optionally a line about how to get out of it.
void ui_show_setup(const char *ssid, const char *password, const char *hint);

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

// The cover of the song is part of the screensaver. ui_cover_wanted gives the address of one that is
// missing, or NULL; from then on the pixels of the previous one aren't used anymore. Answer with
// ui_show_cover, with NULL pixels if there is none.
#define UI_COVER 125 // largest width and height
const char *ui_cover_wanted(void);
void ui_show_cover(const char *url, const uint16_t *pixels, int w, int h);
void ui_woke(void);        // back to normal

void ui_show_notice(const char *text);                       // full screen, over everything; stays
void ui_toast(const char *text);                             // short notice over the player
