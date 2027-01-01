// esp32-mozart-remote: a small touch remote for B&O Mozart products such as the Beoconnect Core.
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "core.h"
#include "cover.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "history.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "player.h"
#include "ui.h"
#include "wifi.h"

#define BRIGHT 80
#define DIMMED 5
#define DIM_AFTER_MS 60000
#define REST_AFTER_MS 120000 // then the screensaver, or dark if nothing plays
#define SAVER_LIGHT 20
#define COVER_AHEAD_MS 5000 // fetched so long before the screensaver starts
#define INVITE_LIGHT 20
#define HICCUP_MS 6000
#define LINK_WAIT_MS 5000 // for music to start, before linking a product
#define HINT_AFTER_MS 10000 // what to do if searching takes this long
#define TURN_CHECK_MS 100
#define USED_MS 3000 // after a touch or movement
#define TURN_STABLE 4 // equal readings in a row before the picture turns
// The BOOT button: shorter is the screen on or off. All happens when it's released.
#define OFF_HOLD_MS 1000
#define SETUP_HOLD_MS 5000

// Guarded by the LVGL lock, like the UI itself.
static player_t player;
static bool connected, was_connected;
static uint32_t lost_at, invited_at, played_at;
static enum { LIT, DIM, SAVER, DARK } light;
static lv_obj_t *shield;
static bool inviting, choosing_wifi;
static bool screen_off; // with the button: stays so until the button or a touch
static uint32_t screen_off_at;
static uint32_t linked_at; // when the user last chose a product to link

static void show_status(const char *text)
{
    lvgl_port_lock(0);
    ui_show_status(text, "");
    lvgl_port_unlock();
}

static void on_searching(void)
{
    lvgl_port_lock(0);
    if (connected) lost_at = lv_tick_get();
    connected = false;
    lvgl_port_unlock();
}

static void on_connected(void)
{
    lvgl_port_lock(0);
    connected = was_connected = true;
    ui_show_player(&player);
    lvgl_port_unlock();
}

// Shows that there is no connection, but not for a hiccup that is over in a few seconds.
static void lost_timer(lv_timer_t *t)
{
    static bool showing, had_wifi;
    static uint32_t since;
    if (connected) showing = false;
    if (connected || (was_connected && lv_tick_elaps(lost_at) < HICCUP_MS)) return;
    bool wifi = wifi_is_connected();
    if (!showing || wifi != had_wifi) since = lv_tick_get();
    showing = true;
    had_wifi = wifi;
    char hint[80] = "";
    if (lv_tick_elaps(since) >= HINT_AFTER_MS) {
        if (wifi) snprintf(hint, sizeof hint, "Hold here to choose a device");
        else snprintf(hint, sizeof hint, "Can't join %s\nHold BOOT 5 s to change", wifi_ssid());
    }
    ui_show_status("Searching…", hint);
}

static void on_devices(const device_t *list, int count, const char *current)
{
    lvgl_port_lock(0);
    ui_show_devices(list, count, current);
    lvgl_port_unlock();
}

static void on_switched(void)
{
    lvgl_port_lock(0);
    memset(&player, 0, sizeof player); // large for a temporary on the stack
    lvgl_port_unlock();
}

// The next two come from the UI, which already holds the lock.
static void find_devices(void)
{
    if (!wifi_is_connected()) return;
    ui_show_device_search();
    core_scan();
}

static void choose_device(const device_t *device)
{
    if (!core_choose(device)) return;
    connected = was_connected = false;
    ui_show_status("Searching…", "");
}

static void on_presets(const char *json, size_t len)
{
    lvgl_port_lock(0);
    player_apply_presets(&player, json, len);
    lvgl_port_unlock();
}

static void on_peers(const char *peers, const char *listeners)
{
    lvgl_port_lock(0);
    if (player_apply_peers(&player, peers, listeners) && connected) {
        ui_show_player(&player);
        for (int i = 0; i < player.peer_count; i++)
            if (player.peers[i].linked && !player.peers[i].waiting) core_read_level(player.peers[i].address);
    }
    lvgl_port_unlock();
}

static void on_level(const char *address, int level)
{
    lvgl_port_lock(0);
    for (int i = 0; i < player.peer_count; i++)
        if (player.peers[i].linked && !strcmp(player.peers[i].address, address)) player.peers[i].volume = level;
    if (connected) ui_show_player(&player);
    lvgl_port_unlock();
}

// The next two also come from the UI.
static void find_peers(void)
{
    if (connected) core_find_peers();
}

static void shift_volume(int peer, int steps, bool start)
{
    for (int i = 0; i < player.peer_count; i++) {
        if (!player.peers[i].linked || (peer != UI_ALL_LINKED && peer != i)) continue;
        core_shift(player.peers[i].address, steps, start, start && peer == i); // a muted one stays so unless meant
    }
}

// The next one comes from the UI, which already holds the lock. Only playing music can be shared, so
// if it's paused it has to start first; link_timer does the rest.
static void link_peer(int i, bool linked)
{
    if (i >= player.peer_count) return;
    peer_t *peer = &player.peers[i];
    bool was_waiting = peer->waiting;
    peer->linked = linked; // at once; the product's own answer follows
    peer->waiting = linked && !player.playing;
    linked_at = lv_tick_get();
    if (peer->waiting) core_play(true);
    else if (linked || !was_waiting) core_link(peer->jid, linked);
    ui_show_player(&player);
}

static bool stop_waiting(void)
{
    bool any = false;
    for (int i = 0; i < player.peer_count; i++) {
        peer_t *peer = &player.peers[i];
        if (!peer->waiting) continue;
        any = true;
        peer->waiting = peer->linked = false;
    }
    return any;
}

static void link_timer(lv_timer_t *t)
{
    if (connected && player.playing) {
        for (int i = 0; i < player.peer_count; i++) {
            if (!player.peers[i].waiting) continue;
            player.peers[i].waiting = false;
            linked_at = lv_tick_get();
            core_link(player.peers[i].jid, true);
        }
    } else if (lv_tick_elaps(linked_at) >= LINK_WAIT_MS && stop_waiting() && connected) {
        ui_show_player(&player);
        ui_toast("Play something first");
    }
}

static void on_core_event(const char *json, size_t len)
{
    lvgl_port_lock(0);
    if (player_apply_event(&player, json, len) && connected) ui_show_player(&player);
    if (player.link_error[0]) {
        // Linking from the B&O app can fail too, but that isn't for the remote to tell.
        if (connected && lv_tick_elaps(linked_at) < 2 * LINK_WAIT_MS)
            ui_toast(strcmp(player.link_error, "silent") ? "Couldn't link" : "Play something first");
        player.link_error[0] = '\0';
        core_find_peers(); // back to what is really linked
    }
    lvgl_port_unlock();
}

static void on_command_failed(void)
{
    lvgl_port_lock(0);
    if (stop_waiting() || lv_tick_elaps(linked_at) < 2 * LINK_WAIT_MS) core_find_peers();
    if (connected) {
        ui_show_player(&player); // back to what the Core last told us
        ui_toast("That didn't work");
    }
    lvgl_port_unlock();
}

static void on_shield_touch(lv_event_t *e)
{
    lv_obj_delete_async(shield);
    shield = NULL;
}

static bool music_plays(void)
{
    return connected && player.playing;
}

// Lifting the remote wakes it, except in the dark with nothing playing: then it only shows a short,
// faint animation, as nobody may have meant to touch it.
static void on_motion(void)
{
    wifi_lifted();
    if (screen_off) return;
    if (light != DARK || !connected || player.playing) {
        lv_display_trigger_activity(NULL);
    } else if (!inviting) {
        inviting = true;
        invited_at = lv_tick_get();
        ui_show_invite();
        ESP_LOGI("light", "invite");
    }
}

static void light_invite(void)
{
    if (!inviting) return;
    uint32_t t = lv_tick_elaps(invited_at);
    inviting = t < UI_INVITE_MS;
    int fade = LV_MIN(t, UI_INVITE_MS - LV_MIN(t, UI_INVITE_MS)); // up from 0 and back
    board_backlight(LV_MIN(fade * INVITE_LIGHT / 1000, INVITE_LIGHT));
}

static char asked_cover[ART_MAX];

static void on_cover(const char *url, const uint16_t *pixels, int w, int h)
{
    lvgl_port_lock(0);
    if (!strcmp(url, asked_cover)) ui_show_cover(url, pixels, w, h);
    lvgl_port_unlock();
}

static void get_cover(void)
{
    const char *url = ui_cover_wanted();
    if (!url || !strcmp(url, asked_cover)) return;
    strlcpy(asked_cover, url, sizeof asked_cover);
    cover_want(url);
}

// Dims when unused. Then the song passes by in large letters while music plays; otherwise it goes
// dark. A touch while dimmed also works as usual, but later, when no button can be seen, it only
// wakes: a shield over everything takes that one touch.
static void light_timer(lv_timer_t *t)
{
    uint32_t idle = lv_display_get_inactive_time(NULL);
    // Only a touch is activity then. One while pressing the button isn't meant to wake.
    if (screen_off && idle + 500 < lv_tick_elaps(screen_off_at)) screen_off = false;
    if (music_plays()) played_at = lv_tick_get();
    if (music_plays() && !screen_off && idle + COVER_AHEAD_MS >= REST_AFTER_MS) get_cover();
    int wanted = LIT;
    if (screen_off) {
        wanted = DARK;
    } else if (idle >= REST_AFTER_MS) {
        // A pause doesn't end the screensaver at once.
        bool pause = light == SAVER && lv_tick_elaps(played_at) < REST_AFTER_MS;
        wanted = music_plays() || pause ? SAVER : DARK;
    } else if (idle >= DIM_AFTER_MS) {
        wanted = DIM;
    }
    if (wanted == light) {
        if (light == DARK) light_invite();
        return;
    }
    static const char *const NAMES[] = {"lit", "dim", "screensaver", "dark"};
    ESP_LOGI("light", "%s", NAMES[wanted]);
    if (wanted == SAVER) ui_show_saver();
    else if (wanted == DARK) ui_show_dark();
    else if (light >= SAVER) ui_woke();
    inviting = false;
    light = wanted;
    board_backlight((int[]){BRIGHT, DIMMED, SAVER_LIGHT, 0}[light]);

    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (light >= SAVER && !shield) {
        shield = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(shield);
        lv_obj_set_size(shield, LV_PCT(100), LV_PCT(100));
        lv_obj_remove_flag(shield, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(shield, on_shield_touch, LV_EVENT_RELEASED, NULL);
    } else if (light < SAVER && shield && lv_indev_get_state(touch) != LV_INDEV_STATE_PRESSED) {
        on_shield_touch(NULL); // lifted, not touched
    }
}

// In the dark everything rests, but stays connected: music started elsewhere wakes the screen.
static void rest_timer(lv_timer_t *t)
{
    board_rest(light == DARK);
    wifi_check(lv_display_get_inactive_time(NULL) < USED_MS, light == DARK);
}

// Turn the picture with the remote. Lying flat keeps the last one.
static void turn_timer(lv_timer_t *t)
{
    static int current, candidate, seen;
    int turns = board_read_turns();
    if (board_moved()) on_motion();
    if (turns < 0 || turns == current) {
        seen = 0;
        return;
    }
    seen = turns == candidate ? seen + 1 : 1;
    candidate = turns;
    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (seen < TURN_STABLE || lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) return;
    current = turns;
    seen = 0;
    board_set_turns(turns);
    ui_set_landscape(turns & 1);
}

static void check_button(void)
{
    static bool down, was_dark;
    static uint32_t since;
    static enum { SCREEN, TURN_OFF, SETUP } action;
    bool pressed = board_button_pressed();
    if (pressed && !down) {
        since = lv_tick_get();
        was_dark = light == DARK;
        action = SCREEN;
    } else if (pressed) {
        int held = lv_tick_elaps(since);
        int wanted = held >= SETUP_HOLD_MS ? SETUP : held >= OFF_HOLD_MS ? TURN_OFF : SCREEN;
        if (wanted != (int)action) {
            action = wanted;
            screen_off = false;
            lv_display_trigger_activity(NULL);
            ui_show_notice(action == SETUP ? "Release to change Wi-Fi" : "Release to turn off");
        }
    } else if (down) {
        if (action == SETUP) {
            wifi_setup_and_restart();
        } else if (action == TURN_OFF) {
            board_off();
        } else if (choosing_wifi) {
            if (wifi_is_saved()) esp_restart(); // back to that one
        } else {
            screen_off = !was_dark;
            screen_off_at = lv_tick_get();
            if (was_dark) lv_display_trigger_activity(NULL);
        }
    }
    down = pressed;
}

static void save_choice(const char *key, int value)
{
    nvs_handle_t nvs;
    if (nvs_open("ui", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u8(nvs, key, value);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void save_accent(int index) { save_choice("accent", index); }
static void save_covers(bool on) { save_choice("covers", on); }

static void load_choices(void)
{
    nvs_handle_t nvs;
    uint8_t value;
    if (nvs_open("ui", NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_u8(nvs, "accent", &value) == ESP_OK) ui_set_accent(value);
    if (nvs_get_u8(nvs, "covers", &value) == ESP_OK) ui_set_covers(value);
    nvs_close(nvs);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    history_start();

    board_init();
    lvgl_port_lock(0);
    ui_init(&(ui_actions_t){core_play, core_skip, core_volume, core_mute, core_preset,
                              find_devices, choose_device, save_accent,
                              find_peers, link_peer, core_leave, shift_volume, save_covers});
    load_choices();
    ui_show_status("Searching…", "");
    board_backlight(BRIGHT);
    lvgl_port_unlock();

    if (wifi_start()) {
        cover_start(on_cover);
        lvgl_port_lock(0);
        lv_timer_create(light_timer, 50, NULL);
        lv_timer_create(lost_timer, 250, NULL);
        lv_timer_create(rest_timer, 200, NULL);
        lv_timer_create(turn_timer, TURN_CHECK_MS, NULL);
        lv_timer_create(link_timer, 100, NULL);
        lvgl_port_unlock();
        core_start(&(core_callbacks_t){on_searching, on_connected, on_presets, on_peers, on_level, on_core_event,
                                       on_command_failed, on_devices, on_switched});
    } else {
        char ssid[33], password[16];
        show_status("Searching…");
        portal_start(ssid, password);
        lvgl_port_lock(0);
        ui_show_setup(ssid, password, wifi_is_saved() ? "Press BOOT to cancel" : "");
        choosing_wifi = true;
        lvgl_port_unlock();
    }

    for (;; vTaskDelay(pdMS_TO_TICKS(20))) {
        lvgl_port_lock(0);
        check_button();
        lvgl_port_unlock();
    }
}
