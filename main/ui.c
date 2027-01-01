#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

LV_FONT_DECLARE(font_text_14);
LV_FONT_DECLARE(font_text_18);
LV_FONT_DECLARE(font_text_22);
LV_FONT_DECLARE(font_text_28);
LV_FONT_DECLARE(font_text_36);
LV_FONT_DECLARE(font_text_64);
LV_FONT_DECLARE(font_text_96);

#define WHITE lv_color_white()
#define GREY lv_color_hex(0x9A9A9A)
#define DARK lv_color_hex(0x262626)

// Light enough for the black play icon. The first is the default; the number is saved, so add new
// ones at the end.
static const uint32_t ACCENTS[] = {0xFFA53D, 0xFF7A66, 0xFF86BC, 0xB9A0FF, 0x62B6FF, 0x5FD38D};
#define ACCENT_COUNT (int)(sizeof ACCENTS / sizeof *ACCENTS)

#define SHORT 172 // the screen's short and long side
#define LONG 320
#define MARGIN 8

#define DRAG_START 20              // pixels before a touch counts as a volume drag
#define SWIPE_START 20             // pixels before a touch turns the page
#define TAP_MOVE 12                // a finger that moved further isn't tapping (just over 1 mm)
#define RESUME_MS 150              // a touch this soon after a swipe or drag continues it
#define VOLUME_PIXELS_PER_STEP 10
#define VOLUME_SEND_MS 250         // while dragging
#define VOLUME_HOLD_MS 1200        // ignore the Core's echo this long after a drag
#define VOLUME_POPUP_MS 700        // the big number stays this long after a drag
#define TOAST_MS 2500
#define HOLD_MS 700 // on the song: choose a device; on play: choose where else to play
#define PEERS_MS 2000 // between looks for changes while linking

#define INVITE_BARS 7
#define INVITE_PITCH 16
#define INVITE_HEIGHT 80

#define SAVER_SPEED 110 // pixels per second
#define SAVER_STILL_MS 10000
#define SAVER_FADE_MS 600
#define SAVER_WAIT_MS 3000 // at most, for the cover
// A new song starts with its cover alone in the middle, which then glides to its place beside the text.
#define INTRO_GLIDE_MS 1500 // from the start
#define INTRO_GLIDE_END_MS 2300
#define INTRO_TEXT_MS 2150

#define VIS_BARS 8
#define VIS_PITCH 8
#define VIS_GAP 2
#define VIS_HEIGHT 40
#define VIS_REST 3 // bar height while paused
#define VIS_MS 50

static ui_actions_t act;
static lv_style_t accent_style, accent_pressed_style;
static int accent;
static player_t shown;

static bool landscape;
enum { PAGE_CONTROLS, PAGE_PLAYER, PAGE_PRESETS, PAGE_COUNT }; // left to right, or top to bottom in landscape
static int page = PAGE_PLAYER;

static lv_obj_t *pages, *controls_page, *player_page, *presets_page;
static lv_obj_t *source_label, *title_label, *artist_label, *progress_bar;
static lv_obj_t *song_label; // artist and title on the controls page
static lv_obj_t *play_buttons[2], *next_buttons[2], *prev_button; // [0] player, [1] controls page
static lv_obj_t *level_bar, *level_minus, *level_plus; // the volume on the controls page, only to look at
static lv_obj_t *visualizer, *vis_bars[VIS_BARS];
static int vis_level[VIS_BARS], vis_target[VIS_BARS];
static lv_obj_t *volume_popup, *popup_label, *popup_bar;
static lv_obj_t *preset_buttons[PRESET_COUNT], *preset_labels[PRESET_COUNT];
static lv_obj_t *dots[PAGE_COUNT];
static lv_obj_t *overlay, *toast;
static lv_obj_t *status_label, *hint_label; // in the overlay, or NULL
static lv_obj_t *invite;                    // shown now and then while asleep, or NULL
static lv_obj_t *saver, *saver_row, *saver_title, *saver_artist; // the song in large letters, or NULL
static lv_obj_t *saver_still, *still_cover, *still_text, *still_title, *still_artist; // the same, standing still
static bool covers_on = true;  // the user's choice
static bool still_waits;       // for its cover
static bool still_intro;       // the cover comes first
static lv_point_t cover_place;
static lv_image_dsc_t cover;   // no data = none
static char cover_url[ART_MAX]; // also set if it turned out that there is none
static bool dark;                           // asleep with nothing playing
static lv_obj_t *picker;                    // the list of devices or NULL
static device_t devices[DEVICES_MAX];
#define PICKER_AGAIN -1
#define PICKER_COVERS -2
// Linking: one product at a time, on top of everything else. All NULL while closed.
static lv_obj_t *links, *links_content, *link_name, *link_button, *done_button;
static lv_obj_t *link_bar, *link_minus, *link_plus, *link_dots[PEERS_MAX];
static char link_jid[sizeof shown.peers->jid]; // the product in view
static uint32_t peers_asked;
static lv_timer_t *toast_timer;

static struct {
    bool pressed, holding;
    lv_point_t start;
    int peer;                    // whose volume: an index, or -1 = the product the remote controls
    int start_level, level, sent;
    int steps, sent_steps;       // since the start, also beyond 0 and 100
    bool shifted;                // other products have been told that it started
    uint32_t last_send, released;
} vol;

static enum { GESTURE_NONE, GESTURE_VOLUME, GESTURE_SWIPE } gesture; // of the latest touch
static bool presets_offered;   // the presets page was opened by itself, not by a swipe
static bool moved;             // too far for a tap
static uint32_t last_contact;  // when a finger was last seen swiping or dragging

/* ---------- small helpers ---------- */

static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(label, "");
    return label;
}

static lv_obj_t *text_box(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = text(parent, font, color);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    return label;
}

static void set_text(lv_obj_t *label, const char *value)
{
    if (strcmp(lv_label_get_text(label), value)) lv_label_set_text(label, value);
}

static void place(lv_obj_t *obj, int x, int y, int w, int h)
{
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
}

static lv_obj_t *button(lv_obj_t *parent, lv_color_t color, lv_event_cb_t on_click, void *data)
{
    lv_obj_t *btn = plain(parent, 0, 0, 0, 0);
    // Bubbling lets a volume drag or a swipe start on a button too.
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_ext_click_area(btn, 3); // no dead gaps between buttons
    lv_obj_set_style_radius(btn, 18, 0);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_mix(GREY, color, LV_OPA_50), LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, data);
    return btn;
}

static lv_obj_t *dot(lv_obj_t *parent, lv_color_t color)
{
    lv_obj_t *obj = plain(parent, 0, 0, 6, 6);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(obj, color, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

// Gives an object the accent color, which follows when another one is chosen.
static lv_obj_t *tint(lv_obj_t *obj, lv_style_selector_t selector)
{
    lv_obj_remove_local_style_prop(obj, LV_STYLE_BG_COLOR, selector); // these would win
    lv_obj_remove_local_style_prop(obj, LV_STYLE_TEXT_COLOR, selector);
    lv_obj_add_style(obj, &accent_style, selector);
    return obj;
}

static lv_obj_t *tint_button(lv_obj_t *btn)
{
    tint(btn, 0);
    lv_obj_remove_local_style_prop(btn, LV_STYLE_BG_COLOR, LV_STATE_PRESSED);
    lv_obj_add_style(btn, &accent_pressed_style, LV_STATE_PRESSED);
    return btn;
}

static void set_accent(int index)
{
    accent = index;
    lv_color_t color = lv_color_hex(ACCENTS[index]);
    lv_style_set_bg_color(&accent_style, color);
    lv_style_set_text_color(&accent_style, color);
    lv_style_set_arc_color(&accent_style, color);
    lv_style_set_bg_color(&accent_pressed_style, lv_color_mix(GREY, color, LV_OPA_50));
    lv_obj_report_style_change(NULL);
}

void ui_set_accent(int index)
{
    if (index >= 0 && index < ACCENT_COUNT) set_accent(index);
}

/* ---------- actions ---------- */

// Asked by every button: did the finger stay put, or was this a swipe or a volume drag?
static bool was_tap(void)
{
    return gesture == GESTURE_NONE && !moved;
}

static void show_playing(bool playing)
{
    shown.playing = playing;
    for (int i = 0; i < 2; i++) {
        lv_obj_t *icon = lv_obj_get_child(play_buttons[i], 0);
        set_text(icon, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        lv_obj_align(icon, LV_ALIGN_CENTER, playing ? 0 : 3, 0);
    }
}

static void on_play(lv_event_t *e)
{
    (void)e;
    if (!was_tap()) return;
    bool play = !shown.playing;
    show_playing(play); // at once; the Core's own event follows
    act.play(play);
}

static void open_links(void);

static void on_hold_play(lv_event_t *e)
{
    (void)e;
    if (!was_tap()) return;
    moved = true; // so that lifting the finger doesn't press the button
    vol.pressed = false;
    open_links();
}

static void on_skip(lv_event_t *e)
{
    if (!was_tap()) return;
    act.skip(lv_event_get_user_data(e) != NULL);
}

static void on_preset(lv_event_t *e)
{
    if (!was_tap()) return;
    act.preset((int)(intptr_t)lv_event_get_user_data(e));
}

static void show_volume(int peer, int level)
{
    char buf[8];
    snprintf(buf, sizeof buf, "%d", level);
    set_text(popup_label, buf);
    lv_bar_set_value(popup_bar, level, LV_ANIM_OFF);
    lv_bar_set_value(peer < 0 ? level_bar : link_bar, level, LV_ANIM_OFF);
}

// The product that is in view while linking, or -1.
static int peer_in_view(void)
{
    for (int i = 0; i < shown.peer_count; i++)
        if (!shown.leader[0] && !strcmp(shown.peers[i].jid, link_jid)) return i;
    return -1;
}

static bool any_linked(void)
{
    for (int i = 0; i < shown.peer_count; i++)
        if (shown.peers[i].linked) return true;
    return false;
}

static void show_muted(bool muted)
{
    shown.muted = muted;
    lv_obj_set_state(level_bar, LV_STATE_DISABLED, muted); // grey
}

static void send_volume(void)
{
    // The products that play along move as many steps, which keeps the balance between them.
    if (vol.steps != vol.sent_steps && (vol.peer >= 0 || (any_linked() && !shown.leader[0]))) {
        vol.last_send = lv_tick_get();
        vol.sent_steps = vol.steps;
        act.shift(vol.peer >= 0 ? vol.peer : UI_ALL_LINKED, vol.steps, !vol.shifted);
        vol.shifted = true;
    }
    if (vol.peer >= 0 || vol.level == vol.sent) return;
    vol.sent = vol.level;
    vol.last_send = lv_tick_get();
    if (shown.muted) act.mute(false);
    show_muted(false);
    act.volume(vol.level);
}

static void show_page(int new_page)
{
    page = new_page;
    for (int i = 0; i < PAGE_COUNT; i++)
        lv_obj_set_style_bg_color(dots[i], i == page ? WHITE : lv_color_hex(0x505050), 0);
}

static void scroll_to_page(lv_anim_enable_t animate)
{
    lv_obj_scroll_to(pages, landscape ? 0 : page * SHORT, landscape ? page * SHORT : 0, animate);
}

static void go_to_page(int new_page, lv_anim_enable_t animate)
{
    presets_offered = false;
    if (new_page == page) return;
    show_page(new_page);
    scroll_to_page(animate);
}

// A touch is a tap, a volume drag or a swipe; the first clear movement decides, and it stays that
// until the next touch. A swipe turns one page however far or fast the finger moves.
// The volume follows the screen's long side, which gives it the most room, and the pages turn along
// the short one: in portrait up/down and sideways, in landscape the other way around.
// The volume moves relative to the finger, so no touch ever jumps to a loud level.
static void turn_links(int by);

static void on_touch(lv_event_t *e)
{
    const bool linking = lv_event_get_current_target(e) == links;
    lv_point_t point;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_indev_get_point(indev, &point);

    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        vol.pressed = true;
        // If the touch panel loses the finger in the middle of a swipe or drag, the rest belongs to
        // it: it mustn't turn another page or press a button.
        if (lv_tick_elaps(last_contact) >= RESUME_MS) gesture = GESTURE_NONE;
        moved = false;
        vol.start = point;
        vol.peer = linking ? peer_in_view() : -1;
        vol.start_level = vol.level = vol.sent = lv_bar_get_value(linking ? link_bar : level_bar);
        vol.steps = vol.sent_steps = 0;
        vol.shifted = false;
        break;
    case LV_EVENT_PRESSING: {
        if (!vol.pressed) break;
        int right = point.x - vol.start.x, up = vol.start.y - point.y;
        int louder = landscape ? right : up;  // along the long side
        int back = landscape ? -up : right;   // along the short side, towards the previous page
        if (LV_ABS(louder) > TAP_MOVE || LV_ABS(back) > TAP_MOVE) moved = true;
        if (gesture == GESTURE_NONE) {
            if (LV_ABS(back) >= SWIPE_START && LV_ABS(back) > LV_ABS(louder)) {
                gesture = GESTURE_SWIPE;
                if (linking) turn_links(back > 0 ? -1 : 1);
                else go_to_page(LV_CLAMP(0, page + (back > 0 ? -1 : 1), PAGE_COUNT - 1), LV_ANIM_ON);
            } else if (linking && (vol.peer < 0 || shown.peers[vol.peer].volume < 0)) {
                break; // only a linked product's volume
            } else if (LV_ABS(louder) >= DRAG_START && LV_ABS(louder) > 2 * LV_ABS(back)) {
                gesture = GESTURE_VOLUME;
                vol.start = point; // start from here, so the volume doesn't jump
                louder = 0;
                lv_obj_move_foreground(volume_popup);
                lv_obj_remove_flag(volume_popup, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (gesture != GESTURE_NONE) last_contact = lv_tick_get();
        if (gesture != GESTURE_VOLUME) break;
        vol.steps = louder / VOLUME_PIXELS_PER_STEP;
        vol.level = LV_CLAMP(0, vol.start_level + vol.steps, 100);
        show_volume(vol.peer, vol.level);
        if (lv_tick_elaps(vol.last_send) >= VOLUME_SEND_MS) send_volume();
        break;
    }
    case LV_EVENT_LONG_PRESSED: // next to the buttons, on the song
        if (linking || gesture || moved || lv_event_get_target(e) != lv_event_get_current_target(e)) break;
        vol.pressed = false;
        act.find_devices();
        break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (!vol.pressed) break;
        vol.pressed = false;
        // The gesture stays set, so the button under the finger ignores the click that follows.
        if (gesture == GESTURE_VOLUME) {
            send_volume();
            vol.holding = true;
            vol.released = lv_tick_get();
        }
        break;
    default:
        break;
    }
}

static void update_links(void);

static void on_tick(lv_timer_t *t)
{
    (void)t;
    if (links && lv_tick_elaps(peers_asked) >= PEERS_MS) {
        peers_asked = lv_tick_get();
        act.find_peers();
    }
    if (vol.pressed) return;
    if (lv_tick_elaps(vol.released) >= VOLUME_POPUP_MS) lv_obj_add_flag(volume_popup, LV_OBJ_FLAG_HIDDEN);
    if (vol.holding && lv_tick_elaps(vol.released) >= VOLUME_HOLD_MS) {
        vol.holding = false;
        show_volume(-1, shown.volume);
        update_links();
    }
}

// Just for looks: the Core doesn't send any sound data. The bars wander while music plays and
// sink when it's paused.
static void on_visualizer(lv_timer_t *t)
{
    (void)t;
    if (page != PAGE_PLAYER) return;
    for (int i = 0; i < VIS_BARS; i++) {
        if (!shown.playing) vis_target[i] = VIS_REST;
        else if (vis_level[i] == vis_target[i]) vis_target[i] = (int)lv_rand(VIS_REST, VIS_HEIGHT);
        int diff = vis_target[i] - vis_level[i];
        if (!diff) continue;
        vis_level[i] += LV_ABS(diff) < 5 ? LV_CLAMP(-1, diff, 1) : diff / 5;
        lv_obj_set_y(vis_bars[i], VIS_HEIGHT - vis_level[i]);
        lv_obj_set_height(vis_bars[i], vis_level[i]);
    }
}

static void update_saver(bool restart); // see "asleep" below

/* ---------- screens ---------- */

static lv_obj_t *new_bar(lv_obj_t *parent)
{
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(bar, DARK, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    return tint(bar, LV_PART_INDICATOR);
}

// One line; text that doesn't fit scrolls by.
static lv_obj_t *scrolling_text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = text(parent, font, color);
    lv_label_set_long_mode(label, LV_LABEL_LONG_SCROLL_CIRCULAR);
    return label;
}

static lv_obj_t *icon_button(lv_obj_t *parent, lv_color_t color, const char *symbol, lv_event_cb_t on_click,
                             void *data)
{
    lv_obj_t *btn = button(parent, color, on_click, data);
    lv_obj_t *icon = text(btn, &lv_font_montserrat_28, lv_color_black());
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return btn;
}

static void build_player(lv_obj_t *parent)
{
    source_label = tint(text_box(parent, &font_text_14, WHITE), 0);
    title_label = scrolling_text(parent, &font_text_22, WHITE);
    artist_label = text_box(parent, &font_text_14, GREY);
    visualizer = plain(parent, 0, 0, 0, 0);
    lv_obj_remove_flag(visualizer, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < VIS_BARS; i++) {
        vis_bars[i] = plain(visualizer, i * VIS_PITCH, VIS_HEIGHT - VIS_REST, VIS_PITCH - VIS_GAP, VIS_REST);
        lv_obj_remove_flag(vis_bars[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(vis_bars[i], 1, 0);
        tint(vis_bars[i], 0);
        lv_obj_set_style_bg_opa(vis_bars[i], LV_OPA_COVER, 0);
        vis_level[i] = vis_target[i] = VIS_REST;
    }
    progress_bar = new_bar(parent);

    play_buttons[0] = tint_button(icon_button(parent, WHITE, LV_SYMBOL_PLAY, on_play, NULL));
    next_buttons[0] = icon_button(parent, WHITE, LV_SYMBOL_NEXT, on_skip, (void *)1);
    lv_obj_add_event_cb(play_buttons[0], on_hold_play, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(parent, on_touch, LV_EVENT_ALL, NULL);
}

// Only to look at; the finger can drag anywhere.
static void build_level(lv_obj_t *parent, lv_obj_t **bar, lv_obj_t **minus, lv_obj_t **plus)
{
    *bar = new_bar(parent);
    lv_obj_set_style_bg_color(*bar, GREY, LV_PART_INDICATOR | LV_STATE_DISABLED);
    *minus = text(parent, &lv_font_montserrat_20, GREY);
    lv_label_set_text(*minus, LV_SYMBOL_MINUS);
    *plus = text(parent, &lv_font_montserrat_20, GREY);
    lv_label_set_text(*plus, LV_SYMBOL_PLUS);
}

// It lies the way the finger drags.
static void place_level(lv_obj_t *bar, lv_obj_t *minus, lv_obj_t *plus)
{
    if (landscape) {
        place(minus, 8, 143, 24, 22);
        place(bar, 38, 149, 238, 10);
        place(plus, 282, 143, 24, 22);
    } else {
        place(plus, 138, 40, 26, 22);
        place(bar, 146, 68, 10, 208);
        place(minus, 138, 282, 26, 22);
    }
}

static void build_controls(lv_obj_t *parent)
{
    song_label = scrolling_text(parent, &font_text_18, WHITE);
    prev_button = icon_button(parent, WHITE, LV_SYMBOL_PREV, on_skip, NULL);
    play_buttons[1] = tint_button(icon_button(parent, WHITE, LV_SYMBOL_PLAY, on_play, NULL));
    next_buttons[1] = icon_button(parent, WHITE, LV_SYMBOL_NEXT, on_skip, (void *)1);
    build_level(parent, &level_bar, &level_minus, &level_plus);
    lv_obj_add_event_cb(play_buttons[1], on_hold_play, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(parent, on_touch, LV_EVENT_ALL, NULL);
}

static void build_presets(lv_obj_t *parent)
{
    for (int i = 0; i < PRESET_COUNT; i++) {
        preset_buttons[i] = button(parent, DARK, on_preset, (void *)(intptr_t)(i + 1));
        preset_labels[i] = text(preset_buttons[i], &font_text_18, WHITE);
        lv_label_set_long_mode(preset_labels[i], LV_LABEL_LONG_WRAP);
        lv_obj_set_style_max_height(preset_labels[i], 2 * lv_font_get_line_height(&font_text_18), 0);
        lv_obj_set_style_text_align(preset_labels[i], LV_TEXT_ALIGN_LEFT, 0);
        // One to four dots in a square: lower left, lower right, upper right, upper left.
        for (int d = 0; d <= i; d++) {
            bool right = d == 1 || d == 2, upper = d >= 2;
            lv_obj_align(tint(dot(preset_buttons[i], WHITE), 0), LV_ALIGN_LEFT_MID, right ? 19 : 10, upper ? -5 : 4);
        }
    }
    lv_obj_add_event_cb(parent, on_touch, LV_EVENT_ALL, NULL);
}

static void build_volume_popup(lv_obj_t *screen)
{
    volume_popup = plain(screen, 0, 0, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(volume_popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(volume_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(volume_popup, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(volume_popup, LV_OPA_COVER, 0);
    popup_label = text(volume_popup, &lv_font_montserrat_48, WHITE);
    lv_obj_align(popup_label, LV_ALIGN_CENTER, 0, -16);
    popup_bar = new_bar(volume_popup);
    lv_obj_set_size(popup_bar, LV_PCT(80), 10);
    lv_obj_align(popup_bar, LV_ALIGN_CENTER, 0, 32);
}

// Every position that depends on how the remote is held.
static void layout(void)
{
    const int w = landscape ? LONG : SHORT, h = landscape ? SHORT : LONG;
    const int text_w = landscape ? 148 : SHORT - 2 * MARGIN;

    lv_obj_set_size(pages, w, h);
    lv_obj_t *const in_order[PAGE_COUNT] = {controls_page, player_page, presets_page};
    for (int i = 0; i < PAGE_COUNT; i++) place(in_order[i], landscape ? 0 : i * w, landscape ? i * h : 0, w, h);

    const int top = landscape ? 18 : 10;
    place(source_label, MARGIN, top, text_w, 18);
    place(title_label, MARGIN, top + 22, text_w, lv_font_get_line_height(&font_text_22));
    place(artist_label, MARGIN, top + 52, text_w, 18);
    const int vis_w = VIS_BARS * VIS_PITCH - VIS_GAP;
    place(visualizer, MARGIN + (text_w - vis_w) / 2, top + 80, vis_w, VIS_HEIGHT);
    place(progress_bar, MARGIN, top + 128, text_w, 3);

    place(song_label, MARGIN, 10, landscape ? 298 : text_w, lv_font_get_line_height(&font_text_18));

    if (landscape) { // the page dots take the right edge
        place(play_buttons[0], 164, 8, 142, 92); // text on the left, buttons on the right
        place(next_buttons[0], 164, 106, 142, 58);
        place(prev_button, 8, 40, 91, 96);
        place(play_buttons[1], 105, 40, 104, 96);
        place(next_buttons[1], 215, 40, 91, 96);
    } else {
        place(play_buttons[0], 8, 150, 156, 88);
        place(next_buttons[0], 8, 244, 156, 60);
        place(prev_button, 8, 40, 122, 78);
        place(play_buttons[1], 8, 124, 122, 96);
        place(next_buttons[1], 8, 226, 122, 78);
    }
    place_level(level_bar, level_minus, level_plus);

    for (int i = 0; i < PRESET_COUNT; i++) {
        if (landscape) place(preset_buttons[i], 8 + (i % 2) * 152, 8 + (i / 2) * 81, 146, 75);
        else place(preset_buttons[i], 8, 8 + i * 74, 156, 68);
        lv_obj_set_width(preset_labels[i], (landscape ? 146 : 156) - 38);
        lv_obj_align(preset_labels[i], LV_ALIGN_LEFT_MID, 32, 0);
    }
    for (int i = 0; i < PAGE_COUNT; i++) {
        int along = SHORT / 2 - 15 + i * 12; // the dots lie in the direction the pages turn
        lv_obj_set_pos(dots[i], landscape ? w - 10 : along, landscape ? along : h - 10);
    }

    lv_obj_update_layout(pages);
    scroll_to_page(LV_ANIM_OFF);
}

static void layout_links(void);

void ui_set_landscape(bool on)
{
    if (landscape == on) return;
    landscape = on;
    layout();
    layout_links();
    update_saver(true);
}

void ui_init(const ui_actions_t *actions)
{
    act = *actions;
    lv_style_init(&accent_style);
    lv_style_init(&accent_pressed_style);
    set_accent(0);
    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (touch) lv_indev_set_long_press_time(touch, HOLD_MS);

    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    pages = plain(screen, 0, 0, 0, 0);
    controls_page = plain(pages, 0, 0, 0, 0);
    player_page = plain(pages, 0, 0, 0, 0);
    presets_page = plain(pages, 0, 0, 0, 0);
    build_controls(controls_page);
    build_player(player_page);
    build_presets(presets_page);

    for (int i = 0; i < PAGE_COUNT; i++) dots[i] = dot(screen, WHITE);
    build_volume_popup(lv_layer_top());
    show_page(page);
    layout();

    static const player_t empty;
    ui_show_player(&empty);
    lv_timer_create(on_tick, 100, NULL);
    lv_timer_create(on_visualizer, VIS_MS, NULL);
}

// The line above the title: the source or, as there is no room for both, who plays along.
static void show_source(void)
{
    char buf[sizeof shown.source + 16];
    const char *other = "";
    int linked = 0;
    for (int i = 0; i < shown.peer_count; i++) {
        if (!shown.peers[i].linked) continue;
        other = shown.peers[i].name;
        linked++;
    }
    if (shown.muted) snprintf(buf, sizeof buf, "Muted");
    else if (shown.leader[0]) snprintf(buf, sizeof buf, "+ %s", shown.leader);
    else if (linked > 1) snprintf(buf, sizeof buf, "+ %d products", linked);
    else if (linked) snprintf(buf, sizeof buf, "+ %s", other);
    else snprintf(buf, sizeof buf, "%s", shown.source);
    set_text(source_label, buf);
}

void ui_show_player(const player_t *p)
{
    if (overlay) {
        lv_obj_delete(overlay);
        overlay = status_label = NULL;
    }
    shown = *p;
    update_links();
    if (presets_offered && p->playing) go_to_page(PAGE_PLAYER, LV_ANIM_ON);

    show_source();
    set_text(title_label, p->title[0] ? p->title : "Nothing playing");
    set_text(artist_label, p->artist);
    char song[sizeof p->artist + sizeof p->title + 8];
    snprintf(song, sizeof song, "%s%s%s", p->artist, p->artist[0] && p->title[0] ? " – " : "", p->title);
    set_text(song_label, song[0] ? song : "Nothing playing");
    show_playing(p->playing);
    show_muted(p->muted);
    update_saver(false);

    if (p->duration > 0) {
        lv_obj_remove_flag(progress_bar, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_range(progress_bar, 0, p->duration);
        lv_bar_set_value(progress_bar, p->progress, LV_ANIM_OFF);
    } else {
        lv_obj_add_flag(progress_bar, LV_OBJ_FLAG_HIDDEN);
    }

    if (!vol.pressed && !vol.holding) show_volume(-1, p->volume);

    for (int i = 0; i < PRESET_COUNT; i++) {
        set_text(preset_labels[i], p->presets[i]);
        if (p->presets[i][0]) lv_obj_remove_flag(preset_buttons[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(preset_buttons[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *new_overlay(void)
{
    if (overlay) lv_obj_delete(overlay);
    status_label = NULL;
    overlay = plain(lv_screen_active(), 0, 0, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE); // blocks the player underneath
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    return overlay;
}

static lv_obj_t *wrapped(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, const char *value)
{
    lv_obj_t *label = text(parent, font, color);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, LV_PCT(90));
    lv_label_set_text(label, value);
    return label;
}

static void on_hold(lv_event_t *e)
{
    (void)e;
    act.find_devices();
}

static void centered_column(lv_obj_t *obj, int gap)
{
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(obj, gap, 0);
}

static void new_spinner(lv_obj_t *parent)
{
    lv_obj_t *spinner = lv_spinner_create(parent);
    lv_spinner_set_anim_params(spinner, 1200, 220);
    lv_obj_set_size(spinner, 56, 56);
    lv_obj_remove_flag(spinner, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(spinner, 6, 0);
    lv_obj_set_style_arc_width(spinner, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(spinner, DARK, 0);
    tint(spinner, LV_PART_INDICATOR);
}

void ui_show_status(const char *value, const char *hint)
{
    if (!status_label) { // otherwise only the text changes, and the spinner keeps going
        lv_obj_t *o = new_overlay();
        centered_column(o, 16);
        lv_obj_add_event_cb(o, on_hold, LV_EVENT_LONG_PRESSED, NULL);
        new_spinner(o);
        status_label = wrapped(o, &font_text_18, WHITE, "");
        hint_label = wrapped(o, &font_text_14, GREY, "");
    }
    set_text(status_label, value);
    set_text(hint_label, hint);
    if (hint[0]) lv_obj_remove_flag(hint_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(hint_label, LV_OBJ_FLAG_HIDDEN);
}

/* ---------- choosing a device ---------- */

static void close_picker(void)
{
    if (picker) lv_obj_delete_async(picker); // may be called by one of its own buttons
    picker = NULL;
}

static void new_picker(void)
{
    close_picker();
    picker = plain(lv_layer_top(), 0, 0, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(picker, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(picker, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(picker, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(picker, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(picker, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(picker, MARGIN, 0);
    centered_column(picker, 6);
}

void ui_set_covers(bool on)
{
    covers_on = on;
}

static void name_covers_button(lv_obj_t *btn)
{
    lv_label_set_text(lv_obj_get_child(btn, 0), covers_on ? "Cover art: on" : "Cover art: off");
}

static void on_picker_button(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i == PICKER_AGAIN) {
        act.find_devices();
        return;
    }
    if (i == PICKER_COVERS) {
        ui_set_covers(!covers_on);
        name_covers_button(lv_event_get_current_target(e));
        act.covers(covers_on);
        return;
    }
    close_picker();
    act.choose(&devices[i]); // choosing the current one just closes the list
}

static lv_obj_t *picker_button(const char *value, int height, int action)
{
    lv_obj_t *btn = button(picker, DARK, on_picker_button, (void *)(intptr_t)action);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(btn, LV_PCT(100), height);
    lv_obj_t *label = wrapped(btn, &font_text_18, WHITE, value);
    lv_obj_set_style_max_height(label, 2 * lv_font_get_line_height(&font_text_18), 0);
    lv_obj_center(label);
    return btn;
}

static void mark_accent(lv_obj_t *row)
{
    for (int i = 0; i < ACCENT_COUNT; i++)
        lv_obj_set_style_outline_opa(lv_obj_get_child(lv_obj_get_child(row, i), 0),
                                     i == accent ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}

static void on_accent(lv_event_t *e)
{
    set_accent((int)(intptr_t)lv_event_get_user_data(e));
    mark_accent(lv_obj_get_parent(lv_event_get_current_target(e)));
    act.accent(accent);
}

// The accent colors, below the devices: rarely needed, and out of the way of stray touches.
static void add_accents(void)
{
    lv_obj_t *row = plain(picker, 0, 0, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < ACCENT_COUNT; i++) {
        lv_obj_t *cell = plain(row, 0, 0, 48, 36); // easier to hit than the circle alone
        lv_obj_add_event_cb(cell, on_accent, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *circle = dot(cell, lv_color_hex(ACCENTS[i]));
        lv_obj_set_size(circle, 20, 20);
        lv_obj_center(circle);
        lv_obj_set_style_outline_color(circle, WHITE, 0);
        lv_obj_set_style_outline_width(circle, 2, 0);
        lv_obj_set_style_outline_pad(circle, 3, 0);
    }
    mark_accent(row);
}

void ui_show_device_search(void)
{
    new_picker();
    lv_obj_set_style_pad_row(picker, 16, 0);
    new_spinner(picker);
    wrapped(picker, &font_text_18, WHITE, "Searching for devices…");
}

void ui_show_devices(const device_t *list, int count, const char *current)
{
    if (!picker && current[0]) return;
    new_picker();
    memcpy(devices, list, count * sizeof *list);
    for (int i = 0; i < count; i++) {
        lv_obj_t *btn = picker_button(list[i].name, 50, i);
        if (strcmp(list[i].host, current)) continue;
        lv_obj_set_width(lv_obj_get_child(btn, 0), LV_PCT(76)); // room for the dot
        lv_obj_align(tint(dot(btn, WHITE), 0), LV_ALIGN_LEFT_MID, 10, 0);
    }
    if (current[0]) {
        add_accents();
        name_covers_button(picker_button("", 44, PICKER_COVERS));
    } else { // the first choice; later the current device closes the list
        lv_obj_t *btn = picker_button("Search again", 36, PICKER_AGAIN);
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), GREY, 0);
    }
    // Centred if it fits, from the top if it has to scroll.
    lv_obj_update_layout(picker);
    if (lv_obj_get_scroll_bottom(picker) > 0 || lv_obj_get_scroll_top(picker) > 0)
        lv_obj_set_flex_align(picker, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
}

/* ---------- linking ---------- */

static void close_links(void)
{
    if (links) lv_obj_delete_async(links); // may be called by one of its own buttons
    links = NULL;
}

static void on_done(lv_event_t *e)
{
    (void)e;
    if (was_tap()) close_links();
}

static void on_link(lv_event_t *e)
{
    (void)e;
    if (!was_tap()) return;
    int i = peer_in_view();
    if (shown.leader[0]) {
        close_links();
        act.leave();
    } else if (i >= 0) {
        act.link(i, !shown.peers[i].linked);
    }
}

static void show(lv_obj_t *obj, bool visible)
{
    if (visible) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void layout_links(void)
{
    if (!links) return;
    const int w = landscape ? LONG : SHORT, h = landscape ? SHORT : LONG;
    place(links_content, 0, 0, w, h);
    place(link_name, MARGIN, 8, landscape ? 298 : 156, lv_font_get_line_height(&font_text_22));
    if (landscape) {
        place(link_button, 8, 40, 146, 96);
        place(done_button, 160, 40, 146, 96);
    } else {
        place(link_button, 8, 40, 122, 150);
        place(done_button, 8, 196, 122, 108);
    }
    place_level(link_bar, link_minus, link_plus);
    update_links();
}

// Everything that depends on the products.
static void update_links(void)
{
    if (!links) return;
    int i = peer_in_view();
    if (i < 0 && shown.peer_count && !shown.leader[0]) { // just opened, or it's gone
        strcpy(link_jid, shown.peers[0].jid);
        i = 0;
    }
    const peer_t *peer = i >= 0 ? &shown.peers[i] : NULL;
    char buf[sizeof shown.leader + 8];
    snprintf(buf, sizeof buf, "From %s", shown.leader);
    set_text(link_name, shown.leader[0] ? buf : peer ? peer->name : "No other products found");

    bool linked = shown.leader[0] || (peer && peer->linked);
    show(link_button, shown.leader[0] || peer);
    lv_obj_set_state(link_button, LV_STATE_CHECKED, linked); // in the accent color
    lv_obj_t *label = lv_obj_get_child(link_button, 0);
    set_text(label, linked ? "Unlink" : "Link");
    lv_obj_set_style_text_color(label, linked ? lv_color_black() : WHITE, 0);

    show(link_bar, peer);
    show(link_minus, peer);
    show(link_plus, peer);
    bool known = peer && linked && peer->volume >= 0;
    lv_obj_set_state(link_bar, LV_STATE_DISABLED, !known);
    if (!vol.pressed && !vol.holding) lv_bar_set_value(link_bar, known ? peer->volume : 0, LV_ANIM_OFF);

    // The large dot is the product in view; the linked ones have the accent color.
    for (int d = 0; d < PEERS_MAX; d++) {
        show(link_dots[d], peer && shown.peer_count > 1 && d < shown.peer_count);
        if (d >= shown.peer_count) continue;
        int size = d == i ? 10 : 6, along = SHORT / 2 - (shown.peer_count - 1) * 7 + d * 14 - size / 2;
        int across = LONG - 7 - size / 2;
        place(link_dots[d], landscape ? across : along, landscape ? along : across, size, size);
        lv_obj_set_style_bg_color(link_dots[d], shown.peers[d].linked ? lv_color_hex(ACCENTS[accent])
                                  : d == i ? WHITE : lv_color_hex(0x505050), 0);
    }
}

static void slide_links(void *obj, int32_t offset)
{
    if (landscape) lv_obj_set_pos(obj, 0, offset);
    else lv_obj_set_pos(obj, offset, 0);
}

static void turn_links(int by)
{
    int i = peer_in_view();
    if (i < 0 || i + by < 0 || i + by >= shown.peer_count) return;
    strcpy(link_jid, shown.peers[i + by].jid);
    vol.holding = false; // that was the other one's volume
    lv_obj_add_flag(volume_popup, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(link_bar, LV_MAX(shown.peers[i + by].volume, 0), LV_ANIM_OFF);
    update_links();
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, links_content);
    lv_anim_set_exec_cb(&a, slide_links);
    lv_anim_set_values(&a, by * SHORT, 0);
    lv_anim_set_duration(&a, 200);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static lv_obj_t *word_button(lv_obj_t *parent, const char *word, lv_event_cb_t on_click)
{
    lv_obj_t *btn = button(parent, DARK, on_click, NULL);
    lv_obj_t *label = text(btn, &font_text_22, WHITE);
    lv_label_set_text(label, word);
    lv_obj_center(label);
    return btn;
}

static void open_links(void)
{
    close_links();
    links = plain(lv_layer_top(), 0, 0, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(links, LV_OBJ_FLAG_CLICKABLE); // blocks the player underneath
    lv_obj_set_style_bg_color(links, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(links, LV_OPA_COVER, 0);
    links_content = plain(links, 0, 0, 0, 0);
    lv_obj_remove_flag(links_content, LV_OBJ_FLAG_CLICKABLE);
    link_name = scrolling_text(links_content, &font_text_22, WHITE);
    link_button = word_button(links_content, "", on_link);
    lv_obj_add_style(link_button, &accent_style, LV_STATE_CHECKED);
    done_button = word_button(links_content, "Done", on_done);
    build_level(links_content, &link_bar, &link_minus, &link_plus);
    for (int i = 0; i < PEERS_MAX; i++) link_dots[i] = dot(links, WHITE);
    lv_obj_add_flag(links_content, LV_OBJ_FLAG_EVENT_BUBBLE); // so that drags on the buttons get here
    lv_obj_add_event_cb(links, on_touch, LV_EVENT_ALL, NULL);
    link_jid[0] = '\0';
    for (int i = shown.peer_count - 1; i >= 0; i--) // start with a linked one
        if (shown.peers[i].linked) strcpy(link_jid, shown.peers[i].jid);
    layout_links();
    peers_asked = lv_tick_get();
    act.find_peers(); // there may be news
}

void ui_show_setup(const char *ssid, const char *password, const char *hint)
{
    lv_obj_t *o = new_overlay();
    centered_column(o, 10);

    wrapped(o, &font_text_22, WHITE, "Wi-Fi setup");
    if (hint[0]) wrapped(o, &font_text_14, WHITE, hint); // no room for both
    else wrapped(o, &font_text_14, GREY, "Scan with your phone");

    char buf[128];
    lv_obj_t *qr = lv_qrcode_create(o);
    lv_qrcode_set_size(qr, 124);
    lv_obj_set_style_border_color(qr, WHITE, 0);
    lv_obj_set_style_border_width(qr, 6, 0);
    snprintf(buf, sizeof buf, "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
    lv_qrcode_update(qr, buf, strlen(buf));

    snprintf(buf, sizeof buf, "or join\n%s\npassword %s\nand open 192.168.4.1", ssid, password);
    lv_obj_set_width(wrapped(o, &font_text_14, GREY, buf), LV_PCT(100)); // the name just fits
}

void ui_show_notice(const char *value)
{
    static lv_obj_t *label;
    if (!label) {
        lv_obj_t *o = plain(lv_layer_sys(), 0, 0, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(o, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        centered_column(o, 0);
        label = wrapped(o, &font_text_22, WHITE, "");
    }
    set_text(label, value);
}

static void hide_toast(lv_timer_t *t)
{
    (void)t;
    lv_obj_delete(toast);
    toast = NULL;
    toast_timer = NULL; // a repeat count of 1 deletes the timer
}

void ui_toast(const char *value)
{
    if (toast) {
        lv_obj_delete(toast);
        lv_timer_delete(toast_timer);
    }
    toast = lv_obj_create(lv_layer_top());
    lv_obj_remove_flag(toast, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(toast, SHORT - 2 * MARGIN, LV_SIZE_CONTENT);
    lv_obj_align(toast, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_set_style_bg_color(toast, WHITE, 0);
    lv_obj_set_style_border_width(toast, 0, 0);
    lv_obj_set_style_radius(toast, 12, 0);
    lv_obj_set_style_pad_all(toast, 8, 0);
    lv_obj_t *label = wrapped(toast, &font_text_14, lv_color_black(), value);
    lv_obj_set_width(label, LV_PCT(100));

    toast_timer = lv_timer_create(hide_toast, TOAST_MS, NULL);
    lv_timer_set_repeat_count(toast_timer, 1);
}

/* ---------- asleep ---------- */

static bool has_presets(void)
{
    for (int i = 0; i < PRESET_COUNT; i++)
        if (shown.presets[i][0]) return true;
    return false;
}

static void move_saver(void *row, int32_t x)
{
    lv_obj_set_x(row, x);
}

static bool cover_is_missing(void)
{
    return covers_on && shown.art[0] && strcmp(shown.art, cover_url);
}

// As high as the text needs, but at most so many lines: then it ends in "...".
static void set_still(lv_obj_t *label, const lv_font_t *font, const char *value, int width, int lines)
{
    lv_point_t size;
    lv_text_get_size(&size, value, font, 0, 0, width, LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_size(label, width, LV_MIN(size.y, lines * lv_font_get_line_height(font)));
    lv_label_set_text(label, value);
    if (value[0]) lv_obj_remove_flag(label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
}

// With a cover beside the text (landscape) or above it, the text is smaller. Returns if there is one.
static bool layout_still(void)
{
    const char *title = lv_label_get_text(saver_title), *artist = lv_label_get_text(saver_artist);
    bool with_cover = covers_on && cover.data && shown.art[0] && !cover_is_missing();
    bool beside = with_cover && landscape;
    int w = landscape ? LONG : SHORT, h = landscape ? SHORT : LONG, text_w = w - 2 * MARGIN, text_h = h;
    if (with_cover) {
        lv_image_set_src(still_cover, &cover);
        lv_obj_remove_flag(still_cover, LV_OBJ_FLAG_HIDDEN);
        cover_place = (lv_point_t){beside ? 14 : (w - UI_COVER) / 2, beside ? (h - UI_COVER) / 2 : 16};
        lv_obj_set_pos(still_cover, cover_place.x, cover_place.y);
        if (beside) text_w = w - 14 - UI_COVER - 12 - MARGIN;
        else text_h = h - 16 - UI_COVER - 4;
    } else {
        lv_obj_add_flag(still_cover, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_size(still_text, text_w, text_h);
    lv_obj_align(still_text, beside ? LV_ALIGN_RIGHT_MID : LV_ALIGN_BOTTOM_MID, beside ? -MARGIN : 0, 0);
    lv_obj_set_style_text_align(still_title, beside ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(still_artist, beside ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
    // Larger would split ordinary words.
    const lv_font_t *font = with_cover ? &font_text_22 : landscape ? &font_text_36 : &font_text_28;
    set_still(still_title, font, title, text_w, with_cover ? 3 : landscape ? 2 : 4);
    set_still(still_artist, font, artist, text_w, with_cover || !landscape ? 2 : 1);
    return with_cover;
}

static int still_length(void)
{
    return (still_intro ? INTRO_TEXT_MS : 0) + SAVER_STILL_MS + 2 * SAVER_FADE_MS;
}

// Does nothing if it's the same: most of the time nothing changes, and then nothing has to be drawn.
static void set_opa(lv_obj_t *obj, int fade)
{
    int opa = LV_CLAMP(0, fade, SAVER_FADE_MS) * 255 / SAVER_FADE_MS;
    if (lv_obj_get_style_opa(obj, 0) != opa) lv_obj_set_style_opa(obj, opa, 0);
}

static void draw_still(void *still, int32_t t)
{
    (void)still;
    if (t > 0) still_waits = false;
    int left = still_length() - t;
    set_opa(still_cover, LV_MIN(t, left));
    set_opa(still_text, LV_MIN(still_intro ? t - INTRO_TEXT_MS : t, left));
    if (!still_intro) return;

    // From 0 to 1024, starting and stopping softly.
    int part = (LV_CLAMP(INTRO_GLIDE_MS, t, INTRO_GLIDE_END_MS) - INTRO_GLIDE_MS) * 1024 / (INTRO_GLIDE_END_MS - INTRO_GLIDE_MS);
    int near = LV_MIN(part, 1024 - part), soft = 4 * near * near / 1024 * near / 1024;
    if (part > 512) soft = 1024 - soft;
    int x = ((landscape ? LONG : SHORT) - UI_COVER) / 2, y = ((landscape ? SHORT : LONG) - UI_COVER) / 2;
    x += (cover_place.x - x) * soft / 1024;
    y += (cover_place.y - y) * soft / 1024;
    if (lv_obj_get_style_x(still_cover, 0) != x || lv_obj_get_style_y(still_cover, 0) != y) lv_obj_set_pos(still_cover, x, y);
}

static void saver_scroll(lv_anim_t *ended);

static void saver_stand(lv_anim_t *ended)
{
    still_intro = layout_still() && !ended; // not each time the same song comes around
    draw_still(saver_still, 0);
    still_waits = !ended && cover_is_missing(); // later it has had its chance
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, saver_still);
    lv_anim_set_exec_cb(&a, draw_still);
    lv_anim_set_values(&a, 0, still_length());
    lv_anim_set_duration(&a, still_length());
    lv_anim_set_delay(&a, still_waits ? SAVER_WAIT_MS : 0);
    lv_anim_set_completed_cb(&a, saver_scroll);
    lv_anim_start(&a);
}

static void saver_scroll(lv_anim_t *ended)
{
    (void)ended;
    int from = lv_obj_get_width(saver), to = -lv_obj_get_width(saver_row);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, saver_row);
    lv_anim_set_exec_cb(&a, move_saver);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, (from - to) * 1000 / SAVER_SPEED);
    lv_anim_set_completed_cb(&a, saver_stand);
    lv_anim_start(&a);
}

// The song stands still for a while, then passes once from right to left, and so on. A new song
// starts from the beginning.
static void update_saver(bool restart)
{
    if (!saver) return;
    const char *title = shown.title[0] ? shown.title : shown.source;
    if (!restart && !strcmp(lv_label_get_text(saver_title), title) &&
        !strcmp(lv_label_get_text(saver_artist), shown.artist)) return;
    set_text(saver_title, title);
    set_text(saver_artist, shown.artist);
    lv_obj_set_style_text_font(saver_row, landscape ? &font_text_96 : &font_text_64, 0);
    lv_obj_update_layout(saver);

    lv_anim_delete(saver_still, NULL);
    lv_anim_delete(saver_row, NULL);
    lv_obj_set_x(saver_row, lv_obj_get_width(saver)); // out of sight
    saver_stand(NULL);
}

static void remove_saver(void)
{
    if (saver) lv_obj_delete(saver); // also ends its animation
    saver = NULL;
}

static void remove_invite(void)
{
    if (invite) lv_obj_delete(invite);
    invite = NULL;
}

void ui_show_saver(void)
{
    close_links();
    remove_saver();
    remove_invite();
    dark = false;
    saver = plain(lv_layer_top(), 0, 0, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(saver, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(saver, LV_OPA_COVER, 0);
    saver_row = plain(saver, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(saver_row, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_flex_flow(saver_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(saver_row, 48, 0);
    saver_title = text(saver_row, &font_text_64, WHITE);
    saver_artist = tint(text(saver_row, &font_text_64, WHITE), 0);
    // The size comes from the row.
    lv_obj_remove_local_style_prop(saver_title, LV_STYLE_TEXT_FONT, 0);
    lv_obj_remove_local_style_prop(saver_artist, LV_STYLE_TEXT_FONT, 0);

    saver_still = plain(saver, 0, 0, LV_PCT(100), LV_PCT(100));
    still_cover = lv_image_create(saver_still);
    lv_obj_set_size(still_cover, UI_COVER, UI_COVER);
    lv_image_set_inner_align(still_cover, LV_IMAGE_ALIGN_CENTER);
    still_text = plain(saver_still, 0, 0, 0, 0);
    centered_column(still_text, 8);
    still_title = text(still_text, &font_text_36, WHITE);
    still_artist = tint(text(still_text, &font_text_36, WHITE), 0);
    lv_label_set_long_mode(still_title, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_long_mode(still_artist, LV_LABEL_LONG_MODE_DOTS);
    update_saver(true);
}

const char *ui_cover_wanted(void)
{
    if (!cover_is_missing()) return NULL;
    cover.data = NULL;
    cover_url[0] = '\0';
    if (saver) lv_obj_add_flag(still_cover, LV_OBJ_FLAG_HIDDEN);
    return shown.art;
}

void ui_show_cover(const char *url, const uint16_t *pixels, int w, int h)
{
    strncpy(cover_url, url, sizeof cover_url - 1);
    cover = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = w, .h = h, .stride = w * 2},
        .data_size = w * h * 2,
        .data = (const uint8_t *)pixels,
    };
    if (!saver || !still_waits) return; // else it's shown the next time the song stands still
    lv_anim_delete(saver_still, NULL);
    saver_stand(NULL);
}

void ui_show_dark(void)
{
    close_links();
    remove_saver();
    dark = true;
}

void ui_woke(void)
{
    bool was_dark = dark, was_saver = saver != NULL;
    dark = false;
    remove_saver();
    remove_invite();
    if (overlay || picker) return;
    if (was_saver) {
        if (page == PAGE_PRESETS) go_to_page(PAGE_PLAYER, LV_ANIM_OFF);
    } else if (was_dark && !shown.playing && has_presets()) {
        // With nothing playing, the next thing wanted is probably something to start.
        go_to_page(PAGE_PRESETS, LV_ANIM_OFF);
        presets_offered = true;
    }
}

// A wave through the bars that swells and sinks once. t runs from 0 to 1000.
static void draw_invite(void *obj, int32_t t)
{
    int swell = LV_MIN(2 * lv_trigo_sin(t * 180 / 1000), 32767); // up from 0, stay, and back
    for (int i = 0; i < INVITE_BARS; i++) {
        int wave = (lv_trigo_sin((t * UI_INVITE_MS / 3500 + 360 * 4 - i * 50) % 360) + 32768) / 2;
        int height = 6 + ((INVITE_HEIGHT - 6) * (swell >> 7) >> 8) * (wave >> 7) / 256;
        lv_obj_set_size(lv_obj_get_child(obj, i), INVITE_PITCH - 6, height);
        lv_obj_align(lv_obj_get_child(obj, i), LV_ALIGN_CENTER, (2 * i - INVITE_BARS + 1) * INVITE_PITCH / 2, -14);
    }
    lv_obj_set_style_opa(obj, LV_MIN(swell >> 6, 255), 0);
}

static void end_invite(lv_anim_t *a)
{
    (void)a;
    lv_obj_delete_async(invite);
    invite = NULL;
}

void ui_show_invite(void)
{
    remove_invite();
    invite = plain(lv_layer_top(), 0, 0, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(invite, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(invite, LV_OPA_COVER, 0);
    lv_obj_t *group = plain(invite, 0, 0, LV_PCT(100), LV_PCT(100));
    for (int i = 0; i < INVITE_BARS; i++) {
        lv_obj_t *bar = plain(group, 0, 0, 0, 0);
        lv_obj_set_style_radius(bar, 4, 0);
        tint(bar, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    }
    lv_obj_t *label = text(group, &font_text_18, WHITE);
    lv_label_set_text(label, "Some music?");
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 54);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, group);
    lv_anim_set_exec_cb(&a, draw_invite);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_duration(&a, UI_INVITE_MS);
    lv_anim_set_completed_cb(&a, end_invite);
    lv_anim_start(&a);
}
