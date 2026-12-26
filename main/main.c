// Beomote: a small touch remote for B&O Mozart products such as the Beoconnect Core.
#include <stdio.h>

#include "board.h"
#include "core.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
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
#define DARK_AFTER_MS 120000
#define INVITE_EVERY_MS 120000
#define INVITE_LIGHT 20
#define HICCUP_MS 6000
#define HINT_AFTER_MS 10000 // what to do if searching takes this long
#define TURN_CHECK_MS 100
#define TURN_STABLE 4 // equal readings in a row before the picture turns
#define FORGET_HOLD_MS 3000

// Guarded by the LVGL lock, like the UI itself.
static player_t player;
static bool connected, was_connected;
static uint32_t lost_at, moved_at, invited_at, played_at;
static lv_obj_t *dark_shield;
static bool inviting;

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
        else snprintf(hint, sizeof hint, "Can't join %s\nHold BOOT to change", wifi_ssid());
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
    player = (player_t){0};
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

static void on_core_event(const char *json, size_t len)
{
    lvgl_port_lock(0);
    if (player_apply_event(&player, json, len) && connected) ui_show_player(&player);
    lvgl_port_unlock();
}

static void on_command_failed(void)
{
    lvgl_port_lock(0);
    if (connected) {
        ui_show_player(&player); // back to what the Core last told us
        ui_toast("That didn't work");
    }
    lvgl_port_unlock();
}

static void on_dark_touch(lv_event_t *e)
{
    lv_obj_delete_async(dark_shield);
    dark_shield = NULL;
}

// In the dark with nothing playing: a short, faint animation every now and then.
static void invite(void)
{
    uint32_t t = lv_tick_elaps(invited_at);
    if (t >= INVITE_EVERY_MS && connected && !player.playing) {
        invited_at = lv_tick_get();
        t = 0;
        inviting = true;
        ui_show_invite();
        ESP_LOGI("light", "invite");
    }
    if (!inviting) return;
    inviting = t < UI_INVITE_MS;
    int fade = LV_MIN(t, UI_INVITE_MS - LV_MIN(t, UI_INVITE_MS)); // up from 0 and back
    board_backlight(LV_MIN(fade * INVITE_LIGHT / 1000, INVITE_LIGHT));
}

// Dims when unused, then goes dark unless music plays. Lifting the remote or touching it brightens it again.
// A touch while dimmed also works as usual, but in the dark, when no button can be seen, it only
// wakes: a shield over everything takes that one touch.
static void light_timer(lv_timer_t *t)
{
    static enum { LIT, DIM, DARK } light;
    uint32_t idle = LV_MIN(lv_display_get_inactive_time(NULL), lv_tick_elaps(moved_at));
    if (connected && player.playing) played_at = lv_tick_get();
    bool dark = LV_MIN(idle, lv_tick_elaps(played_at)) >= DARK_AFTER_MS;
    int wanted = dark ? DARK : idle >= DIM_AFTER_MS ? DIM : LIT;
    if (wanted == light) {
        if (light == DARK) invite();
        return;
    }
    if (light == DARK) {
        ESP_LOGI("light", "woken by %s",
                 idle >= DIM_AFTER_MS ? "music" : lv_tick_elaps(moved_at) < 1000 ? "motion" : "touch");
        ui_woke();
        inviting = false;
    }
    invited_at = lv_tick_get();
    if (wanted == DARK) ESP_LOGI("light", "dark");
    light = wanted;
    board_backlight(light == DARK ? 0 : light == DIM ? DIMMED : BRIGHT);

    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (light == DARK && !dark_shield) {
        dark_shield = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(dark_shield);
        lv_obj_set_size(dark_shield, LV_PCT(100), LV_PCT(100));
        lv_obj_remove_flag(dark_shield, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(dark_shield, on_dark_touch, LV_EVENT_RELEASED, NULL);
    } else if (light != DARK && dark_shield && lv_indev_get_state(touch) != LV_INDEV_STATE_PRESSED) {
        on_dark_touch(NULL); // lifted, not touched
    }
}

// Turn the picture with the remote. Lying flat keeps the last one.
static void turn_timer(lv_timer_t *t)
{
    static int current, candidate, seen;
    int turns = board_read_turns();
    if (board_moved()) moved_at = lv_tick_get();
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

static void save_accent(int index)
{
    nvs_handle_t nvs;
    if (nvs_open("ui", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u8(nvs, "accent", index);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void load_accent(void)
{
    nvs_handle_t nvs;
    uint8_t index;
    if (nvs_open("ui", NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_u8(nvs, "accent", &index) == ESP_OK) ui_set_accent(index);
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
                              find_devices, choose_device, save_accent});
    load_accent();
    ui_show_status("Searching…", "");
    lvgl_port_unlock();
    board_backlight(BRIGHT);

    if (wifi_start()) {
        lvgl_port_lock(0);
        lv_timer_create(light_timer, 50, NULL);
        lv_timer_create(lost_timer, 250, NULL);
        lv_timer_create(turn_timer, TURN_CHECK_MS, NULL);
        lvgl_port_unlock();
        core_start(&(core_callbacks_t){on_searching, on_connected, on_presets, on_core_event,
                                       on_command_failed, on_devices, on_switched});
    } else {
        char ssid[33], password[16];
        show_status("Searching…");
        portal_start(ssid, password);
        lvgl_port_lock(0);
        ui_show_setup(ssid, password);
        lvgl_port_unlock();
    }

    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(100))) {
        held = board_button_pressed() ? held + 100 : 0;
        if (held >= FORGET_HOLD_MS) {
            show_status("Restarting…");
            wifi_forget_and_restart();
        }
    }
}
