// Draws the remote's screens on a PC and saves them as images, no hardware needed.
//   preview <output folder> <events.txt> <presets.json>
// events.txt holds notifications from the Core, one JSON object per line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "player.h"
#include "ui.h"

#define W 172
#define H 320
static uint16_t fb[W * H];
static int w = W, h = H;
static uint32_t now;
static lv_point_t finger;
static bool down;
static char log_text[512];

static uint32_t tick(void) { return now; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { lv_display_flush_ready(d); }
static void read_touch(lv_indev_t *i, lv_indev_data_t *d)
{
    d->point = finger;
    d->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static void run(int ms)
{
    for (int i = 0; i < ms; i += 10) { now += 10; lv_timer_handler(); }
}
static void save(const char *dir, const char *name)
{
    char path[512];
    run(100);
    lv_refr_now(NULL);
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6 %d %d 255\n", w, h);
    for (int i = 0; i < W * H; i++) {
        uint16_t c = fb[i];
        fputc((c >> 11) * 255 / 31, f);
        fputc(((c >> 5) & 63) * 255 / 63, f);
        fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
}
static void drag(int x1, int y1, int x2, int y2)
{
    finger = (lv_point_t){x1, y1};
    down = true;
    run(50);
    for (int i = 1; i <= 20; i++) {
        finger = (lv_point_t){x1 + (x2 - x1) * i / 20, y1 + (y2 - y1) * i / 20};
        run(20);
    }
    run(50); // let the last position be read before lifting the finger
    down = false;
    run(600);
}

static void note(const char *what, int v)
{
    size_t n = strlen(log_text);
    snprintf(log_text + n, sizeof log_text - n, "%s=%d ", what, v);
}
static void a_play(bool v) { note("play", v); }
static void a_skip(bool v) { note("skip", v); }
static void a_volume(int v) { note("vol", v); }
static void a_mute(bool v) { note("mute", v); }
static void a_preset(int v) { note("preset", v); }
static void a_find(void) { note("find", 1); }
static void a_choose(const device_t *d) { note("choose", d->host[0]); }
static void a_accent(int i) { note("accent", i); }
static void a_covers(bool on) { note("covers", on); }
static int peers_asked;
static void a_find_peers(void) { peers_asked++; }
static void a_shift(int peer, int steps, bool start)
{
    size_t n = strlen(log_text);
    snprintf(log_text + n, sizeof log_text - n, "shift%d=%d%s ", peer, steps, start ? "!" : "");
}
static void a_link(int i, bool v) { note(v ? "link" : "unlink", i); }
static void a_leave(void) { note("leave", 1); }
static void expect(const char *step, const char *want)
{
    bool ok = !strcmp(log_text, want);
    printf("%s %-22s %s%s%s\n", ok ? "ok  " : "FAIL", step, log_text, ok ? "" : " wanted ", ok ? "" : want);
    if (!ok) atexit((void (*)(void))abort);
    log_text[0] = 0;
}

static void move(int x1, int y1, int x2, int y2, int ms)
{
    down = true;
    for (int t = 0; t <= ms; t += 10) {
        finger = (lv_point_t){x1 + (x2 - x1) * t / ms, y1 + (y2 - y1) * t / ms};
        run(10);
    }
}
// The same, given along the direction the pages turn (sideways, or down in landscape) and across it.
static void swipe(int from, int across1, int to, int across2, int ms)
{
    if (w > h) move(across1, from, across2, to, ms);
    else move(from, across1, to, across2, ms);
}
static void lift(int ms)
{
    down = false;
    run(ms);
}
// The page whose dot is lit and that is really in view, checked after a swipe.
static void expect_page(const char *step, int want)
{
    run(600);
    lv_refr_now(NULL);
    int lit = -1;
    for (int i = 0; i < 3; i++)
        if (fb[w > h ? (h / 2 - 12 + i * 12) * w + w - 7 : (h - 7) * w + w / 2 - 12 + i * 12] == 0xFFFF) lit = i;
    bool ok = lit == want && !log_text[0];
    printf("%s %s: page %d %s\n", ok ? "ok  " : "FAIL", step, lit, log_text);
    if (!ok) exit(1);
}

// The first column that isn't black, or -1: how far the screensaver has come.
static int leftmost_text(void)
{
    for (int x = 0; x < w; x++)
        for (int y = 0; y < h; y++)
            if (fb[y * w + x]) return x;
    return -1;
}

// Do the visualizer's bars change within half a second?
static bool bars_move(void)
{
    static uint16_t before[W * H];
    run(20);
    lv_refr_now(NULL);
    memcpy(before, fb, sizeof fb);
    run(500);
    lv_refr_now(NULL);
    for (int y = 90; y < 130; y++)
        if (memcmp(before + y * w + 10, fb + y * w + 10, 140 * sizeof *fb)) return true;
    return false;
}

int main(int argc, char **argv)
{
    if (argc != 4) { fprintf(stderr, "usage: preview <out> <events.txt> <presets.json>\n"); return 2; }
    const char *out = argv[1];
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_buffers(d, fb, NULL, sizeof fb, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, read_touch);
    lv_timer_set_period(lv_indev_get_read_timer(in), 15); // as in main/board.c

    ui_init(&(ui_actions_t){a_play, a_skip, a_volume, a_mute, a_preset, a_find, a_choose, a_accent,
                              a_find_peers, a_link, a_leave, a_shift, a_covers});
    ui_show_setup("esp32-mozart-remote", "k7wm3xpa", "Press BOOT to cancel");
    save(out, "1-setup-cancel");
    ui_show_setup("esp32-mozart-remote", "k7wm3xpa", "");
    save(out, "1-setup");
    ui_show_status("Searching…", "");
    save(out, "2-searching");
    move(86, 160, 86, 160, 900);
    lift(100);
    expect("hold on searching", "find=1 ");
    ui_show_status("Searching…", "Hold here to choose a device");
    save(out, "2-searching-hint");

    player_t p = {0};
    static char buf[16384];
    FILE *f = fopen(argv[3], "rb");
    size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (!n || !player_apply_presets(&p, buf, n)) { puts("FAIL presets"); return 1; }
    fclose(f);
    f = fopen(argv[2], "r");
    if (!f) { perror(argv[2]); return 1; }
    while (fgets(buf, sizeof buf, f)) player_apply_event(&p, buf, strlen(buf));
    fclose(f);
    printf("title='%s' artist='%s' source='%s' volume=%d %d/%ds presets='%s','%s','%s','%s'\n", p.title,
           p.artist, p.source, p.volume, p.progress, p.duration, p.presets[0], p.presets[1], p.presets[2],
           p.presets[3]);
    ui_show_player(&p);
    save(out, "3-player");

    p.volume = 40;
    p.playing = false;
    for (int landscape = 0; landscape < 2; landscape++) {
        const char *kind = landscape ? "landscape" : "portrait";
        char name[64];
        if (landscape) {
            w = H, h = W;
            lv_display_set_resolution(d, w, h);
            lv_display_set_buffers(d, fb, NULL, sizeof fb, LV_DISPLAY_RENDER_MODE_DIRECT);
            ui_set_landscape(true);
            // still on the presets page after turning; go back to the player
            drag(100, 80, 100, 80);
            expect("page kept when turned", "preset=1 ");
            run(3000);
            swipe(20, 80, 150, 80, 400);
            lift(600);
            expect("swipe to player", "");
        }
        printf("-- %s\n", kind);
        ui_show_player(&p);
        snprintf(name, sizeof name, "4-player-%s", kind);
        save(out, name);
        int play_x = landscape ? 238 : 86, play_y = landscape ? 50 : 190;
        int next_y = landscape ? 128 : 274;
        int text_x = 80, text_y = 50;

        drag(play_x, play_y, play_x, play_y);
        expect("tap play", "play=1 ");
        ui_show_player(&p);
        drag(play_x, next_y, play_x, next_y);
        expect("tap next", "skip=1 ");
        run(1000);
        bool still = !bars_move();
        p.playing = true;
        ui_show_player(&p);
        bool ok_bars = still && bars_move();
        printf("%s bars move only while playing\n", ok_bars ? "ok  " : "FAIL");
        if (!ok_bars) return 1;
        snprintf(name, sizeof name, "4-playing-%s", kind);
        save(out, name);
        p.playing = false;
        ui_show_player(&p);

        swipe(20, 80, 150, 80, 400);
        lift(600);
        expect("swipe to controls", "");
        snprintf(name, sizeof name, "8-controls-%s", kind);
        save(out, name);
        int cx[] = {landscape ? 54 : 69, landscape ? 157 : 69, landscape ? 260 : 69};
        int cy[] = {landscape ? 88 : 79, landscape ? 88 : 172, landscape ? 88 : 265};
        drag(cx[0], cy[0], cx[0], cy[0]);
        expect("controls: previous", "skip=0 ");
        drag(cx[1], cy[1], cx[1], cy[1]);
        expect("controls: play", "play=1 ");
        ui_show_player(&p);
        drag(cx[2], cy[2], cx[2], cy[2]);
        expect("controls: next", "skip=1 ");
        // The volume bar: level 40, then just after a drag to 46, then grey while muted.
        for (int step = 0; step < 3; step++) {
            if (step == 1) {
                if (landscape) drag(150, 154, 230, 154);
                else drag(151, 200, 151, 120);
                expect("drag on the volume bar", "vol=41 vol=46 ");
                run(300); // the big number goes away
            }
            if (step == 2) {
                p.muted = true;
                run(1500);
                ui_show_player(&p);
            }
            snprintf(name, sizeof name, "8-controls-level%d-%s", step, kind);
            save(out, name);
            int level = step == 1 ? 46 : 40, ends = 0;
            uint16_t want = lv_color_to_u16(lv_color_hex(step == 2 ? 0x9A9A9A : 0xFFA53D));
            for (int i = 5; i < (landscape ? 233 : 203); i++) // from the quiet end
                if (fb[landscape ? 154 * w + 38 + i : (275 - i) * w + 151] == want) ends = i + 1;
            int full = landscape ? 238 : 208;
            bool ok = LV_ABS(ends - full * level / 100) <= 2;
            printf("%s volume bar shows %d: %d of %d px\n", ok ? "ok  " : "FAIL", level, ends, full);
            if (!ok) return 1;
        }
        p.muted = false;
        ui_show_player(&p);
        swipe(162, 80, 10, 80, 60);
        lift(0);
        expect_page("fast flick turns one page", 1);
        swipe(20, 80, 152, 80, 100);
        lift(0);
        expect_page("and back", 0);
        swipe(162, 80, 86, 80, 100);
        lift(30); // the touch panel loses the finger for a moment
        swipe(86, 80, 5, 80, 100);
        lift(0);
        expect_page("interrupted swipe turns one page", 1);
        swipe(152, 60, 112, 60, 100);
        swipe(112, 60, 112, 150, 300);
        lift(0);
        expect_page("swipe that wobbles leaves the volume alone", 2);
        swipe(20, 60, 152, 60, 200);
        lift(0);
        expect_page("back to player", 1);

        // Start on the play button: nothing but a still finger may press it.
        const int along = landscape ? play_y : play_x, across = landscape ? play_x : play_y;
        swipe(along, across, along - 17, across, 100);
        lift(0);
        expect_page("too short a swipe does nothing", 1);
        swipe(along, across, along - 48, across, 100);
        lift(60);
        swipe(along - 48, across, along - 46, across, 60);
        lift(0);
        expect_page("interrupted swipe presses no button", 2);
        swipe(20, across, 80, across, 100);
        lift(60);
        move(play_x, play_y, play_x, play_y, 60);
        lift(0);
        expect_page("also not on the page it turns to", 1);
        move(play_x, play_y, play_x + 8, play_y - 8, 100);
        lift(600);
        expect("slightly shaky tap", "play=1 ");
        ui_show_player(&p);
        drag(text_x, text_y, text_x, text_y);
        expect("tap text does nothing", "");
        move(text_x, text_y, text_x, text_y, 900);
        lift(100);
        expect("hold on the song", "find=1 ");
        move(play_x, play_y, play_x, play_y, 900);
        lift(100);
        expect("hold on play", "");
        snprintf(name, sizeof name, "D-no-peers-%s", kind);
        save(out, name);
        const char *const two = "[{\"friendlyName\":\"Beosound A5\",\"jid\":\"1.2.3@x\",\"ipAddress\":\"1.2.3.4\"},"
                                "{\"friendlyName\":\"Living room\",\"jid\":\"1.2.4@x\"}]";
        if (!player_apply_peers(&p, two, "[]") || p.peer_count != 2) { puts("FAIL peers"); return 1; }
        ui_show_player(&p); // the open page fills in
        int before = peers_asked;
        run(4100);
        printf("%s looks for changes while open\n", peers_asked == before + 2 ? "ok  " : "FAIL");
        if (peers_asked != before + 2) return 1;
        snprintf(name, sizeof name, "D-unlinked-%s", kind);
        save(out, name);
        int link_x = 69, link_y = landscape ? 88 : 115, done_x = landscape ? 233 : 69, done_y = landscape ? 88 : 250;
        if (landscape) drag(100, 88, 180, 88);
        else drag(69, 200, 69, 120);
        expect("no volume unless linked", "");
        drag(link_x, link_y, link_x, link_y);
        expect("link first product", "link=0 ");
        player_apply_peers(&p, two, "[{\"jid\":\"1.2.3@x\"}]");
        p.peers[0].volume = 28;
        ui_show_player(&p);
        snprintf(name, sizeof name, "D-linked-%s", kind);
        save(out, name);
        if (landscape) drag(100, 88, 180, 88);
        else drag(69, 200, 69, 120);
        expect("its own volume", "shift0=1! shift0=6 ");
        snprintf(name, sizeof name, "D-volume-%s", kind);
        save(out, name);
        p.peers[0].volume = 34;
        ui_show_player(&p);
        run(1500);
        drag(link_x, link_y, link_x, link_y);
        expect("unlink it", "unlink=0 ");
        swipe(150, 80, 20, 80, 200);
        lift(600);
        expect("swipe to second product", "");
        snprintf(name, sizeof name, "D-second-%s", kind);
        save(out, name);
        drag(link_x, link_y, link_x, link_y);
        expect("link second product", "link=1 ");
        swipe(150, 80, 20, 80, 200);
        lift(600);
        drag(link_x, link_y, link_x, link_y);
        expect("no third product", "link=1 ");
        swipe(20, 80, 150, 80, 200);
        lift(600);
        drag(link_x, link_y, link_x, link_y);
        expect("back to the first", "unlink=0 ");
        drag(done_x, done_y, done_x, done_y);
        expect("done", "");
        snprintf(name, sizeof name, "D-player-linked-%s", kind);
        save(out, name);
        drag(play_x, play_y, play_x, play_y);
        expect("play after linking", "play=1 ");
        ui_show_player(&p);
        if (landscape) drag(20, 60, 100, 60);
        else drag(text_x, 130, text_x, 50);
        expect("volume of all", "shift-1=1! vol=41 shift-1=6 vol=46 ");
        p.volume = 2;
        run(1500);
        ui_show_player(&p);
        if (landscape) drag(140, 60, 40, 60);
        else drag(text_x, 40, text_x, 140);
        bool beyond = strstr(log_text, "vol=0 ") && strstr(log_text, "shift-1=-8 ") && !strstr(strstr(log_text, "vol=0 ") + 1, "vol=");
        printf("%s the others go on when one is at 0  %s\n", beyond ? "ok  " : "FAIL", log_text);
        if (!beyond) return 1;
        log_text[0] = 0;
        p.volume = 40;
        run(1500);
        ui_show_player(&p);
        const char *const following = "{\"eventType\":\"WebSocketEventPlaybackMetadata\",\"eventData\":{"
            "\"title\":\"Song\",\"artistName\":\"Artist\",\"remoteLeader\":{\"friendlyName\":\"Beoconnect Core\"}}}";
        player_t alone = p;
        player_apply_event(&p, following, strlen(following));
        ui_show_player(&p);
        snprintf(name, sizeof name, "D-player-following-%s", kind);
        save(out, name);
        if (landscape) drag(20, 60, 100, 60);
        else drag(text_x, 130, text_x, 50);
        expect("following: only its own volume", "vol=41 vol=46 ");
        run(1500);
        move(play_x, play_y, play_x, play_y, 900);
        lift(100);
        snprintf(name, sizeof name, "D-following-%s", kind);
        save(out, name);
        drag(link_x, link_y, link_x, link_y);
        expect("unlink from leader", "leave=1 ");
        p = alone;
        p.peer_count = 0;
        memset(p.peers, 0, sizeof p.peers);
        ui_show_player(&p);
        const device_t list[] = {{"Beosound A5", "a", "1"}, {"Beoconnect Core", "b", "2"}};
        ui_show_devices(list, 2, "b");
        run(50);
        drag(text_x, text_y, text_x, text_y);
        expect("closed list stays closed", "");
        ui_show_device_search();
        snprintf(name, sizeof name, "9-search-%s", kind);
        save(out, name);
        ui_show_devices(list, 2, "b");
        snprintf(name, sizeof name, "9-devices-%s", kind);
        save(out, name);
        ui_show_player(&p); // updates keep coming; the list stays
        drag(w / 2, landscape ? 33 : 68, w / 2, landscape ? 33 : 68);
        expect("choose first device", "choose=97 ");
        ui_show_devices(list, 2, ""); // first start: must choose
        run(50);
        drag(w / 2, landscape ? 138 : 216, w / 2, landscape ? 138 : 216);
        expect("search again", "find=1 ");
        ui_show_devices(list, 2, "b");
        run(50);
        drag(w / 2, landscape ? 89 : 124, w / 2, landscape ? 89 : 124);
        expect("current device closes list", "choose=98 ");
        ui_show_device_search();
        ui_show_devices(list, 2, "b");
        run(50);
        int blue_x = landscape ? 232 : 86, blue_y = landscape ? 138 : 209;
        drag(blue_x, blue_y, blue_x, blue_y);
        expect("choose blue", "accent=4 ");
        snprintf(name, sizeof name, "B-blue-%s", kind);
        save(out, name);
        drag(w / 2, landscape ? 89 : 124, w / 2, landscape ? 89 : 124);
        expect("the list stayed open", "choose=98 ");
        snprintf(name, sizeof name, "C-blue-%s", kind);
        save(out, name);
        uint16_t c = fb[(play_y - 30) * w + play_x];
        printf("%s play button is blue\n", c == lv_color_to_u16(lv_color_hex(0x62B6FF)) ? "ok  " : "FAIL");
        if (c != lv_color_to_u16(lv_color_hex(0x62B6FF))) return 1;
        ui_show_device_search();
        ui_show_devices(list, 2, "b");
        run(50);
        if (landscape) { // it's below the edge
            move(w / 2, 120, w / 2, 40, 300);
            lift(600);
        }
        int covers_y = landscape ? 142 : 255;
        drag(w / 2, covers_y, w / 2, covers_y);
        expect("covers off", "covers=0 ");
        snprintf(name, sizeof name, "9-covers-off-%s", kind);
        save(out, name);
        drag(w / 2, covers_y, w / 2, covers_y);
        expect("covers on", "covers=1 ");
        if (landscape) {
            move(w / 2, 40, w / 2, 120, 300);
            lift(600);
        }
        drag(w / 2, landscape ? 89 : 124, w / 2, landscape ? 89 : 124);
        expect("closed again", "choose=98 ");
        ui_set_accent(0);
        drag(play_x, play_y, play_x, play_y);
        expect("play works after closing", "play=1 ");
        ui_show_player(&p);
        p.muted = true;
        ui_show_player(&p);
        snprintf(name, sizeof name, "7-muted-%s", kind);
        save(out, name);
        if (landscape) drag(60, 110, 110, 110);
        else drag(text_x, 110, text_x, 60);
        bool unmuted = !strncmp(log_text, "mute=0 vol=", 11) && !strstr(log_text + 1, "mute");
        printf("%s drag while muted       %s\n", unmuted ? "ok  " : "FAIL", log_text);
        if (!unmuted) return 1;
        log_text[0] = 0;
        p.muted = false;
        run(1500);
        ui_show_player(&p);
        // Start on the play button: only the volume may change.
        for (int dir = 1; dir >= -1; dir -= 2) {
            finger = (lv_point_t){play_x, play_y};
            down = true;
            run(50);
            for (int i = 1; i <= 60; i++) {
                if (landscape) finger.x = play_x + dir * i;
                else finger.y = play_y - dir * i;
                run(20);
            }
            run(50);
            if (dir > 0) {
                snprintf(name, sizeof name, "5-volume-%s", kind);
                save(out, name);
            }
            down = false;
            run(100);
            int last = -1;
            const char *at = log_text;
            while ((at = strstr(at, "vol="))) last = atoi(at += 4);
            bool ok = dir > 0 ? last == 44 : last == 36;
            ok = ok && !strstr(log_text, "play") && !strstr(log_text, "mute");
            printf("%s drag %s 60 px from play  %s\n", ok ? "ok  " : "FAIL", dir > 0 ? "louder " : "quieter", log_text);
            if (!ok) return 1;
            log_text[0] = 0;
            run(1500); // the Core's level (40) comes back
        }
        expect_page("still on player", 1);
        // Turning the remote keeps the page, whichever it is.
        for (int want = 0; want < 3; want++) {
            swipe(20, 80, 150, 80, 200);
            lift(600);
            for (int i = 0; i < want; i++) {
                swipe(150, 80, 20, 80, 200);
                lift(600);
            }
            expect_page("before turning", want);
            uint16_t before[W * H];
            memcpy(before, fb, sizeof fb);
            for (int i = 0; i < 2; i++) {
                int old_w = w;
                w = h, h = old_w;
                lv_display_set_resolution(d, w, h);
                ui_set_landscape(w > h);
                expect_page(i ? "turned back" : "turned", want);
            }
            // below the title, which keeps scrolling
            bool same = !memcmp(before + 150 * w, fb + 150 * w, (h - 150) * w * sizeof *fb);
            printf("%s same picture after turning back\n", same ? "ok  " : "FAIL");
            if (!same) return 1;
            swipe(want == 2 ? 20 : 150, 80, want == 2 ? 150 : 20, 80, 200);
            lift(600);
            if (want == 1) {
                swipe(20, 80, 150, 80, 200);
                lift(600);
            }
        }
        expect_page("player again", 1);
        p.playing = true;
        ui_show_player(&p);
        swipe(150, 80, 20, 80, 400);
        lift(600);
        ui_show_saver();
        run(300);
        lv_refr_now(NULL);
        bool fades = leftmost_text() >= 0;
        run(700);
        lv_refr_now(NULL);
        static uint16_t stood[W * H];
        memcpy(stood, fb, sizeof fb);
        snprintf(name, sizeof name, "D-saver-still-%s", kind);
        save(out, name);
        run(9000);
        lv_refr_now(NULL);
        bool stands = !memcmp(stood, fb, sizeof fb);
        run(1300);
        lv_refr_now(NULL);
        bool gone = leftmost_text() < 0 || leftmost_text() > w - 40;
        printf("%s saver: fades in, stands still, leaves\n", fades && stands && gone ? "ok  " : "FAIL");
        if (!fades || !stands || !gone) return 1;
        int first = -1, x1, x2;
        for (int t = 0; t < 1000 && first < 0; t += 10) {
            run(10);
            lv_refr_now(NULL);
            if (leftmost_text() >= 0) first = t;
        }
        run(500);
        lv_refr_now(NULL);
        x1 = leftmost_text();
        run(300);
        lv_refr_now(NULL);
        x2 = leftmost_text();
        bool passes = first >= 0 && x1 - x2 > 25 && x1 - x2 < 41;
        printf("%s saver: text after %d ms, then from x %d to %d in 300 ms\n", passes ? "ok  " : "FAIL", first, x1, x2);
        if (!passes) return 1;
        run(landscape ? 2500 : 1500);
        snprintf(name, sizeof name, "D-saver-title-%s", kind);
        save(out, name);
        p.progress++;
        ui_show_player(&p);
        lv_refr_now(NULL);
        bool kept = leftmost_text() >= 0 && leftmost_text() < 20;
        player_t other = p;
        strcpy(other.title, "Ååh");
        strcpy(other.artist, "Édith Ñandú");
        ui_show_player(&other);
        lv_refr_now(NULL);
        bool restarted = leftmost_text() < 0; // about to fade in
        run(1000);
        lv_refr_now(NULL);
        restarted = restarted && leftmost_text() > 20;
        run(10300);
        printf("%s saver: goes on with the same song, starts over with another\n", kept && restarted ? "ok  " : "FAIL");
        if (!kept || !restarted) return 1;
        run(landscape ? 4000 : 2600);
        snprintf(name, sizeof name, "D-saver-artist-%s", kind);
        save(out, name);
        bool again = false; // stands still a second time
        for (int t = 0; t < 30000 && !again; t += 500) {
            lv_refr_now(NULL);
            memcpy(stood, fb, sizeof fb);
            run(500);
            lv_refr_now(NULL);
            again = leftmost_text() >= 0 && !memcmp(stood, fb, sizeof fb);
        }
        printf("%s saver: stands still again after passing\n", again ? "ok  " : "FAIL");
        if (!again) return 1;
        strcpy(other.title, "Concerto for Violoncello and Orchestra in B minor, Op. 104: Adagio ma non troppo");
        strcpy(other.artist, "Göteborgs Symfoniker and a Very Long List of Others");
        ui_show_player(&other);
        run(1000);
        snprintf(name, sizeof name, "D-saver-long-%s", kind);
        save(out, name);
        strcpy(other.artist, "");
        strcpy(other.title, "Radio");
        ui_show_player(&other);
        run(1000);
        snprintf(name, sizeof name, "D-saver-short-%s", kind);
        save(out, name);
        ui_show_player(&p);
        ui_woke();
        expect_page("woken from saver on presets: player", 1);
        swipe(20, 80, 150, 80, 400);
        lift(600);
        ui_show_saver();
        run(1000);
        p.playing = false;
        ui_show_player(&p);
        ui_woke();
        expect_page("woken from saver on controls, paused: stays", 0);
        swipe(150, 80, 20, 80, 400);
        lift(600);
        ui_show_saver();
        run(500);
        ui_show_dark();
        ui_show_invite();
        run(2000);
        snprintf(name, sizeof name, "A-invite-%s", kind);
        save(out, name);
        run(UI_INVITE_MS);
        expect_page("invite ends by itself", 1);
        ui_show_dark();
        ui_show_invite();
        run(1000);
        ui_woke();
        lv_refr_now(NULL);
        expect_page("woken during invite, paused: presets", 2);
        p.playing = true;
        ui_show_player(&p);
        expect_page("music starts: back to player", 1);
        ui_woke();
        expect_page("woken while playing: stays", 1);
        p.playing = false;
        ui_show_player(&p);
        ui_show_dark();
        ui_woke();
        expect_page("woken from the dark, paused: presets", 2);
        swipe(20, 80, 150, 80, 400);
        lift(600);
        expect_page("swipe away", 1);
        swipe(150, 80, 20, 80, 400);
        lift(600);
        expect("swipe to presets", "");
        p.playing = true;
        ui_show_player(&p);
        expect_page("chosen presets page stays when music starts", 2);
        p.playing = false;
        ui_show_player(&p);
        snprintf(name, sizeof name, "6-presets-%s", kind);
        save(out, name);
        int px = landscape ? 238 : 86, py = landscape ? 40 : 116;
        drag(px, py, px, py);
        expect("tap preset 2", "preset=2 ");
        // Start on a preset: only the volume may change.
        if (landscape) drag(162, 40, 242, 40);
        else drag(86, 200, 86, 120);
        expect("drag on the presets", "vol=41 vol=46 ");
        expect_page("still on presets", 2);
        run(3000);
    }
    static uint16_t square[UI_COVER * UI_COVER]; // a made-up cover: a slope of colors with a white frame
    for (int y = 0; y < UI_COVER; y++)
        for (int x = 0; x < UI_COVER; x++) {
            bool frame = x < 2 || y < 2 || x >= UI_COVER - 2 || y >= UI_COVER - 2;
            square[y * UI_COVER + x] = frame ? 0xFFFF : (x / 4) << 11 | 20 << 5 | (31 - y / 5);
        }
    for (int landscape = 0; landscape < 2; landscape++) {
        const char *kind = landscape ? "landscape" : "portrait";
        int cx = landscape ? 14 + 10 : 86, cy = landscape ? 86 : 16 + 10; // inside the cover
        char name[64];
        w = landscape ? H : W;
        h = landscape ? W : H;
        lv_display_set_resolution(d, w, h);
        ui_set_landscape(landscape);
        ui_woke();
        p.playing = true;
        strcpy(p.title, "Concerto for Violoncello and Orchestra in B minor");
        strcpy(p.artist, "Göteborgs Symfoniker");
        snprintf(p.art, sizeof p.art, "http://a/%s", kind);
        ui_show_player(&p);
        const char *url = ui_cover_wanted();
        bool ok = url && !strcmp(url, p.art);
        ui_show_saver();
        run(2500);
        lv_refr_now(NULL);
        ok = ok && leftmost_text() < 0; // waits for it
        ui_show_cover(p.art, square, UI_COVER, UI_COVER);
        run(1300);
        lv_refr_now(NULL);
        ok = ok && leftmost_text() == (w - UI_COVER) / 2 && !fb[(h - 30) * w + w - 30]; // alone in the middle
        run(600);
        snprintf(name, sizeof name, "E-cover-glides-%s", kind);
        save(out, name);
        run(1600);
        lv_refr_now(NULL);
        ok = ok && (!landscape || leftmost_text() == 14);
        ok = ok && fb[cy * w + cx] && !ui_cover_wanted();
        snprintf(name, sizeof name, "E-cover-long-%s", kind);
        save(out, name);
        printf("%s cover: waited for, then shown\n", ok ? "ok  " : "FAIL");
        if (!ok) return 1;
        // The letters pass, and then the cover is in its place at once: its frame is white there.
        int fx = landscape ? 14 : 86, fy = landscape ? 86 : 16;
        for (int part = 0; part < 2; part++) {
            for (int blank = 1; blank >= 0; blank--)
                for (int t = 0; t < 60000 && (leftmost_text() < 0) != blank; t += 20) {
                    run(20);
                    lv_refr_now(NULL);
                }
            run(700);
            lv_refr_now(NULL);
            ok = ok && (fb[fy * w + fx] == 0xFFFF) == (part == 1);
        }
        printf("%s cover: comes alone only the first time\n", ok ? "ok  " : "FAIL");
        if (!ok) return 1;
        strcpy(p.title, "Let you know");
        strcpy(p.artist, "Seb Wildblood");
        ui_show_player(&p);
        run(3500);
        lv_refr_now(NULL);
        ok = fb[cy * w + cx] && !ui_cover_wanted(); // same album
        snprintf(name, sizeof name, "E-cover-short-%s", kind);
        save(out, name);
        strcat(p.art, "2");
        strcpy(p.title, "Radio");
        ui_show_player(&p);
        ok = ok && ui_cover_wanted();
        ui_show_cover(p.art, NULL, 0, 0);
        run(1000);
        lv_refr_now(NULL);
        ok = ok && !fb[cy * w + cx] && leftmost_text() > 0 && !ui_cover_wanted();
        strcat(p.art, "3");
        ui_show_player(&p);
        ok = ok && ui_cover_wanted();
        ui_woke();
        ui_show_saver();
        run(4000); // no answer
        lv_refr_now(NULL);
        ok = ok && leftmost_text() > 0;
        ui_show_cover(p.art, square, 80, UI_COVER); // late, and narrow
        run(500);
        lv_refr_now(NULL);
        ok = ok && !fb[cy * w + cx];
        bool seen = false;
        for (int t = 0; t < 40000 && !seen; t += 500) {
            run(500);
            lv_refr_now(NULL);
            seen = fb[(landscape ? 30 : 20) * w + (landscape ? 76 : 86)] == 0xFFFF || fb[cy * w + (landscape ? 76 : 86)];
            seen = seen && t > 12000;
        }
        ok = ok && seen;
        strcat(p.art, "4");
        ui_set_covers(false);
        ui_show_player(&p);
        ok = ok && !ui_cover_wanted();
        ui_woke();
        ui_show_saver();
        run(1000); // no waiting
        lv_refr_now(NULL);
        ok = ok && leftmost_text() > 0;
        ui_set_covers(true);
        ok = ok && ui_cover_wanted();
        printf("%s cover: same album, turned off, none, and too late\n", ok ? "ok  " : "FAIL");
        if (!ok) return 1;
        p.art[0] = '\0';
        ui_show_player(&p);
        ui_woke();
    }
    ui_show_notice("Release to turn off");
    save(out, "7-turn-off");
    ui_show_notice("Release to change Wi-Fi");
    save(out, "7-change-wifi");
    return 0;
}
