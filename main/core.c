#include "core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "history.h"
#include "mdns.h"
#include "nvs.h"
#include "wifi.h"

// Every B&O Mozart product announces _beocore._tcp, with its name from the B&O app as "name".
// The announced port (5222) is for something else; the API is on 80 and events on 9339.
#define SERVICE "_beocore"

#define LOST BIT0
#define SWITCH BIT1 // the user chose another device, in `pending`
#define MESSAGE_MAX 8192
#define PEERS_JSON_MAX 3072
#define SCAN_ROUNDS 7
#define VOLUME_RETRY_MS 200
#define VOLUMES_MAX 9 // the chosen device and the products playing along

static const char *TAG = "core";
static core_callbacks_t cb;
static EventGroupHandle_t events;
static QueueHandle_t commands;
static device_t chosen;  // kept in flash; "" before the first choice
static device_t pending; // see SWITCH
static device_t known[DEVICES_MAX]; // every device seen since the start, guarded by `scanning`
static int known_count;
static SemaphoreHandle_t scanning;
static volatile bool online;
static struct { int event, type, sock_errno, close_code; } loss; // why the connection ended

typedef enum { CMD_PLAY, CMD_PAUSE, CMD_NEXT, CMD_PREV, CMD_VOLUME, CMD_MUTE, CMD_PRESET, CMD_SCAN,
               CMD_PEERS, CMD_LEVEL, CMD_LINK, CMD_UNLINK, CMD_LEAVE } command_type_t;
typedef struct {
    command_type_t type;
    int value;
    char to[72]; // another product: its Beolink or IP address
} command_t;

/* ---------- discovery ---------- */

static bool copy_ipv4(char out[16], const mdns_ip_addr_t *a)
{
    for (; a; a = a->next) {
        if (a->addr.type == ESP_IPADDR_TYPE_V4) {
            snprintf(out, 16, IPSTR, IP2STR(&a->addr.u_addr.ip4));
            return true;
        }
    }
    return false;
}

static bool look_up(char out[16], const char *host)
{
    // Asking for a direct answer comes first: Wi-Fi resends those, but not multicast.
    for (int i = 0; i < 4; i++) {
        mdns_result_t *r = NULL;
        mdns_query_generic(host, NULL, NULL, MDNS_TYPE_A, i & 1 ? MDNS_QUERY_MULTICAST : MDNS_QUERY_UNICAST, 600, 1,
                           &r);
        bool found = r && copy_ipv4(out, r->addr);
        mdns_query_results_free(r);
        if (found) return true;
    }
    return false;
}

// Adds an answer to `known`, or updates it. Returns true if the device is new.
static bool remember(const mdns_result_t *r)
{
    device_t d = {0};
    if (!r->hostname || !copy_ipv4(d.address, r->addr)) return false; // incomplete; the next round may help
    strlcpy(d.host, r->hostname, sizeof d.host);
    for (size_t i = 0; i < r->txt_count; i++)
        if (!strcmp(r->txt[i].key, "name") && r->txt[i].value) strlcpy(d.name, r->txt[i].value, sizeof d.name);
    if (!d.name[0]) strlcpy(d.name, d.host, sizeof d.name);

    int i = 0;
    while (i < known_count && strcasecmp(known[i].host, d.host)) i++;
    if (i == DEVICES_MAX) return false;
    known[i] = d;
    if (i < known_count) return false;
    known_count++;
    ESP_LOGI(TAG, "found %s at %s", d.host, d.address);
    return true;
}

// Searches the network and copies every device seen since the start. Answers do get lost on Wi-Fi,
// so it asks several times, until two rounds in a row bring nothing new.
static int scan(device_t list[DEVICES_MAX])
{
    xSemaphoreTake(scanning, portMAX_DELAY);
    for (int round = 0, quiet = 0; round < SCAN_ROUNDS && (quiet < 2 || !known_count); round++) {
        mdns_result_t *results = NULL;
        mdns_query_generic(NULL, SERVICE, "_tcp", MDNS_TYPE_PTR,
                           round & 1 ? MDNS_QUERY_MULTICAST : MDNS_QUERY_UNICAST, 700, 16, &results);
        bool news = false;
        for (mdns_result_t *r = results; r; r = r->next) news |= remember(r);
        mdns_query_results_free(results);
        quiet = news ? 0 : quiet + 1;
    }
    int count = known_count;
    memcpy(list, known, sizeof known);
    xSemaphoreGive(scanning);
    return count;
}

/* ---------- HTTP ---------- */

static esp_http_client_handle_t open_http(const char *address, const char *path, esp_http_client_method_t method)
{
    const esp_http_client_config_t cfg = {
        .host = address, .path = path, .port = 80, .method = method, .timeout_ms = address == chosen.address ? 4000 : 1500,
        .transport_type = HTTP_TRANSPORT_OVER_TCP,
    };
    return esp_http_client_init(&cfg);
}

static bool send_to(const char *address, esp_http_client_method_t method, const char *path, const char *body)
{
    if (!address[0]) return false;
    esp_http_client_handle_t http = open_http(address, path, method);
    if (!http) return false;
    esp_http_client_set_header(http, "Content-Type", "application/json");
    esp_http_client_set_post_field(http, body, strlen(body));
    esp_err_t err = esp_http_client_perform(http);
    int status = esp_http_client_get_status_code(http);
    esp_http_client_cleanup(http);
    ESP_LOGI(TAG, "%s %s %s -> %s, %d", address == chosen.address ? "" : address, path, body, esp_err_to_name(err), status);
    return err == ESP_OK && status >= 200 && status < 300;
}

static bool send_json(esp_http_client_method_t method, const char *path, const char *body)
{
    return send_to(chosen.address, method, path, body);
}

// Returns the length of the reply, or 0. The reply is zero-terminated.
static int get_from(const char *address, const char *path, char *buf, int size)
{
    int len = 0;
    esp_http_client_handle_t http = open_http(address, path, HTTP_METHOD_GET);
    if (http && esp_http_client_open(http, 0) == ESP_OK) {
        esp_http_client_fetch_headers(http);
        len = esp_http_client_read_response(http, buf, size - 1);
        if (len < 0 || esp_http_client_get_status_code(http) != 200) len = 0;
    }
    if (http) esp_http_client_cleanup(http);
    buf[len] = '\0';
    return len;
}

static int get(const char *path, char *buf, int size) { return get_from(chosen.address, path, buf, size); }

static void load_presets(void)
{
    char *buf = malloc(MESSAGE_MAX);
    int len = buf ? get("/api/v1/setup/presets", buf, MESSAGE_MAX) : 0;
    if (len) cb.presets(buf, len);
    free(buf);
}

static void load_peers(void)
{
    char *peers = malloc(PEERS_JSON_MAX), *listeners = malloc(PEERS_JSON_MAX);
    if (peers && listeners && get("/api/v1/beolink/peers", peers, PEERS_JSON_MAX) &&
        get("/api/v1/beolink/listeners", listeners, PEERS_JSON_MAX)) cb.peers(peers, listeners);
    free(peers);
    free(listeners);
}

/* ---------- which device ---------- */

static void load_choice(void)
{
    nvs_handle_t nvs;
    size_t size = sizeof chosen;
    if (nvs_open("core", NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_blob(nvs, "chosen", &chosen, &size) != ESP_OK || size != sizeof chosen) {
        chosen = (device_t){0};
        size = sizeof chosen.host; // an earlier version only saved the host name
        if (nvs_get_str(nvs, "device", chosen.host, &size) != ESP_OK) chosen.host[0] = '\0';
        strlcpy(chosen.name, chosen.host, sizeof chosen.name);
    }
    nvs_close(nvs);
    if (chosen.host[0]) known[known_count++] = chosen; // always in the list, even while it's off
}

static void save_choice(void)
{
    nvs_handle_t nvs;
    if (nvs_open("core", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_blob(nvs, "chosen", &chosen, sizeof chosen);
    nvs_commit(nvs);
    nvs_close(nvs);
}

// Is the chosen device still at its old address? Both its host name and its id end with the
// serial number.
static bool still_there(void)
{
    char buf[256];
    const char *serial = strrchr(chosen.host, '-');
    return chosen.address[0] && serial && get("/api/v1/beolink/self", buf, sizeof buf) > 0 &&
           strstr(buf, serial + 1);
}

// Finds the chosen device. With none chosen yet, a single device is used without asking; with
// several the user has to choose.
static bool find(void)
{
    if (chosen.host[0]) {
        char address[16];
        if (look_up(address, chosen.host)) {
            if (strcmp(address, chosen.address)) {
                strlcpy(chosen.address, address, sizeof chosen.address);
                save_choice();
            }
        } else if (!still_there()) {
            return false;
        }
    } else {
        static device_t list[DEVICES_MAX];
        int count = scan(list);
        if (count > 1) {
            cb.devices(list, count, "");
            xEventGroupWaitBits(events, SWITCH, false, false, portMAX_DELAY);
        }
        if (count != 1) return false;
        chosen = list[0];
        save_choice();
    }
    ESP_LOGI(TAG, "using %s at %s", chosen.host, chosen.address);
    return true;
}

bool core_choose(const device_t *device)
{
    if (!strcasecmp(device->host, chosen.host)) return false;
    pending = *device;
    xEventGroupSetBits(events, SWITCH);
    return true;
}

/* ---------- volume ---------- */

// The latest volume wanted for each product. During a drag new ones come faster than they can be
// sent, and only the newest matters.
static struct volume {
    char address[16]; // "" = the chosen device
    int value;        // its level, or for another product the steps from `base`
    int base, sent;
    bool start, unmute, wanted;
} volumes[VOLUMES_MAX];
static SemaphoreHandle_t volume_lock;

static int read_level(const char *address)
{
    char buf[256];
    if (!get_from(address, "/api/v1/sound/volume", buf, sizeof buf)) return -1;
    cJSON *root = cJSON_Parse(buf);
    const cJSON *level = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "level"), "level");
    int value = cJSON_IsNumber(level) ? level->valueint : -1;
    cJSON_Delete(root);
    return value;
}

static bool send_volume(struct volume *v)
{
    const char *address = v->address[0] ? v->address : chosen.address;
    int level = v->value;
    if (v->address[0]) {
        if (v->start) { // it has buttons of its own, so ask
            int now = read_level(address);
            if (now < 0) return false;
            v->base = v->sent = now;
            v->start = false;
        }
        level += v->base;
        level = level < 0 ? 0 : level > 100 ? 100 : level;
        if (v->unmute && !send_to(address, HTTP_METHOD_PUT, "/api/v1/sound/volume/mute", "{\"muted\":false}")) return false;
        if (level == v->sent) return true;
    }
    char body[32];
    snprintf(body, sizeof body, "{\"level\":%d}", level);
    if (!send_to(address, HTTP_METHOD_PUT, "/api/v1/sound/volume/level", body)) return false;
    v->sent = level;
    if (v->address[0]) cb.level(v->address, level);
    return true;
}

static bool send_volumes(void)
{
    bool all_ok = true;
    for (;;) {
        xSemaphoreTake(volume_lock, portMAX_DELAY);
        int i = 0;
        while (i < VOLUMES_MAX && !volumes[i].wanted) i++;
        struct volume v = {0};
        if (i < VOLUMES_MAX) {
            v = volumes[i];
            volumes[i].wanted = volumes[i].start = volumes[i].unmute = false;
        }
        xSemaphoreGive(volume_lock);
        if (i == VOLUMES_MAX) return all_ok;

        bool ok = send_volume(&v);
        if (!ok) { // harmless to repeat, unless there is a newer one
            vTaskDelay(pdMS_TO_TICKS(VOLUME_RETRY_MS));
            if (!volumes[i].wanted) all_ok &= ok = send_volume(&v);
        }
        xSemaphoreTake(volume_lock, portMAX_DELAY);
        if (!strcmp(volumes[i].address, v.address)) {
            volumes[i].base = v.base;
            volumes[i].sent = v.sent;
            if (!ok) {
                volumes[i].start |= v.start;
                volumes[i].unmute |= v.unmute;
            }
        }
        xSemaphoreGive(volume_lock);
    }
}

/* ---------- commands ---------- */

static bool run(command_t c)
{
    char path[112];
    switch (c.type) {
    case CMD_PLAY: return send_json(HTTP_METHOD_POST, "/api/v1/playback/command/play", "{}");
    case CMD_PAUSE: return send_json(HTTP_METHOD_POST, "/api/v1/playback/command/pause", "{}");
    case CMD_NEXT: return send_json(HTTP_METHOD_POST, "/api/v1/playback/command/skip", "{}");
    case CMD_PREV: return send_json(HTTP_METHOD_POST, "/api/v1/playback/command/prev", "{}");
    case CMD_VOLUME: return send_volumes();
    case CMD_MUTE:
        return send_json(HTTP_METHOD_PUT, "/api/v1/sound/volume/mute",
                         c.value ? "{\"muted\":true}" : "{\"muted\":false}");
    case CMD_PRESET:
        snprintf(path, sizeof path, "/api/v1/playback/preset/%d/trigger", c.value);
        return send_json(HTTP_METHOD_POST, path, "{}");
    case CMD_SCAN: {
        static device_t list[DEVICES_MAX];
        int count = scan(list);
        cb.devices(list, count, chosen.host);
        return true;
    }
    case CMD_PEERS:
        load_peers();
        return true;
    case CMD_LEVEL: {
        int level = read_level(c.to);
        if (level >= 0) cb.level(c.to, level);
        return true;
    }
    case CMD_LINK: // whether it worked arrives as an event
    case CMD_UNLINK:
        snprintf(path, sizeof path, "/api/v1/beolink/%s/%s", c.type == CMD_LINK ? "expand" : "unexpand", c.to);
        return send_json(HTTP_METHOD_POST, path, "{}");
    case CMD_LEAVE: return send_json(HTTP_METHOD_POST, "/api/v1/beolink/leave", "{}");
    }
    return false;
}

static void command_task(void *arg)
{
    command_t c;
    for (;;) {
        xQueueReceive(commands, &c, portMAX_DELAY);
        if (!run(c)) cb.command_failed();
    }
}

static bool enqueue_to(command_type_t type, int value, const char *to)
{
    command_t c = {.type = type, .value = value};
    strlcpy(c.to, to, sizeof c.to);
    bool ok = xQueueSend(commands, &c, 0);
    if (!ok) ESP_LOGW(TAG, "command dropped");
    return ok;
}

static bool enqueue(command_type_t type, int value) { return enqueue_to(type, value, ""); }

static void want_volume(const char *address, int value, bool start, bool unmute)
{
    xSemaphoreTake(volume_lock, portMAX_DELAY);
    struct volume *v = NULL;
    bool queued = false; // then send_volumes is still to come, or not done yet
    for (int i = 0; i < VOLUMES_MAX; i++) {
        queued |= volumes[i].wanted;
        if (!v && !strcmp(volumes[i].address, address)) v = &volumes[i];
    }
    for (int i = 1; i < VOLUMES_MAX && !v; i++) { // the first is the chosen device's
        if (volumes[i].wanted) continue;
        v = &volumes[i];
        *v = (struct volume){.start = true};
        strlcpy(v->address, address, sizeof v->address);
    }
    if (v) {
        v->value = value;
        v->start |= start;
        v->unmute |= unmute;
        v->wanted = queued || enqueue(CMD_VOLUME, 0);
    }
    xSemaphoreGive(volume_lock);
}

void core_play(bool play) { enqueue(play ? CMD_PLAY : CMD_PAUSE, 0); }
void core_skip(bool forward) { enqueue(forward ? CMD_NEXT : CMD_PREV, 0); }
void core_volume(int level) { want_volume("", level, false, false); }
void core_shift(const char *address, int steps, bool start, bool unmute)
{
    if (address[0]) want_volume(address, steps, start, unmute);
}
void core_mute(bool mute) { enqueue(CMD_MUTE, mute); }
void core_preset(int slot) { enqueue(CMD_PRESET, slot); }
void core_scan(void) { enqueue(CMD_SCAN, 0); }
void core_find_peers(void) { enqueue(CMD_PEERS, 0); }
void core_link(const char *jid, bool linked) { enqueue_to(linked ? CMD_LINK : CMD_UNLINK, 0, jid); }
void core_read_level(const char *address) { enqueue_to(CMD_LEVEL, 0, address); }
void core_leave(void) { enqueue(CMD_LEAVE, 0); }

/* ---------- notifications ---------- */

static void on_websocket(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    static char message[MESSAGE_MAX];
    static size_t used;
    static bool overflow, lost_noted;
    const esp_websocket_event_data_t *e = event_data;

    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        used = 0;
        overflow = false;
        online = true;
        lost_noted = false;
        ESP_LOGI(TAG, "connected");
        cb.connected();
        core_find_peers();
        break;
    case WEBSOCKET_EVENT_DATA:
        // Text (1) or continuation (0); long messages arrive in pieces.
        if (e->op_code != 1 && e->op_code != 0) break;
        if (e->op_code == 1 && e->payload_offset == 0) {
            used = 0;
            overflow = false;
        }
        if (used + e->data_len > sizeof message) overflow = true;
        if (!overflow && e->data_len > 0) {
            memcpy(message + used, e->data_ptr, e->data_len);
            used += e->data_len;
        }
        if (e->fin && e->payload_offset + e->data_len >= e->payload_len && !overflow && used) {
            cb.event(message, used);
            // The event only says that the linked products changed, not which they are.
            if (memmem(message, used, "\"beolinkListeners\"", 18)) core_find_peers();
            used = 0;
        }
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
    case WEBSOCKET_EVENT_ERROR:
    case WEBSOCKET_EVENT_FINISH:
        if (!lost_noted) {
            lost_noted = true; // the first event tells most
            loss.event = id;
            loss.type = e ? e->error_handle.error_type : 0;
            loss.sock_errno = e ? e->error_handle.esp_transport_sock_errno : 0;
            loss.close_code = e ? e->close_status_code : 0;
        }
        xEventGroupSetBits(events, LOST);
        break;
    }
}

// One connection, from start until it is lost. The Core first sends its whole state as events.
// Returns false if it never got connected.
static bool follow(void)
{
    char uri[40];
    snprintf(uri, sizeof uri, "ws://%s:9339/", chosen.address);
    const esp_websocket_client_config_t cfg = {
        .uri = uri,
        .disable_auto_reconnect = true, // core_task does it: the address may have changed
        .ping_interval_sec = 5,
        .pingpong_timeout_sec = 15,
        .network_timeout_ms = 5000,
        .task_stack = 6144,
        .buffer_size = 2048,
    };
    online = false;
    xEventGroupClearBits(events, LOST);
    esp_websocket_client_handle_t ws = esp_websocket_client_init(&cfg);
    if (!ws) return false;
    esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, on_websocket, NULL);
    if (esp_websocket_client_start(ws) == ESP_OK)
        xEventGroupWaitBits(events, LOST | SWITCH, false, false, portMAX_DELAY);
    bool was_online = online && !(xEventGroupGetBits(events) & SWITCH);
    int reason, drops = wifi_drops(&reason);
    if (was_online)
        history_add("connection lost: event %d type %d errno %d close %d, signal %d, Wi-Fi drops %d (%d)", loss.event,
                    loss.type, loss.sock_errno, loss.close_code, wifi_signal(), drops, reason);
    else if (!online)
        ESP_LOGW(TAG, "no answer from %s", chosen.address);
    esp_websocket_client_destroy(ws);
    return was_online;
}

static void core_task(void *arg)
{
    bool try_same = false; // after a short hiccup the device is most likely still where it was
    for (;; xEventGroupWaitBits(events, SWITCH, false, false, pdMS_TO_TICKS(500))) {
        cb.searching();
        wifi_wait_connected();
        if (xEventGroupClearBits(events, SWITCH) & SWITCH) {
            chosen = pending;
            save_choice();
            ESP_LOGI(TAG, "switching to %s at %s", chosen.host, chosen.address);
            cb.switched();
            load_presets();
        } else if (!try_same) {
            if (!find()) continue;
            load_presets();
        }
        try_same = follow();
    }
}

void core_start(const core_callbacks_t *callbacks)
{
    cb = *callbacks;
    events = xEventGroupCreate();
    commands = xQueueCreate(16, sizeof(command_t));
    scanning = xSemaphoreCreateMutex();
    volume_lock = xSemaphoreCreateMutex();
    load_choice();
    ESP_ERROR_CHECK(mdns_init());
    xTaskCreate(core_task, "core", 6144, NULL, 4, NULL);
    xTaskCreate(command_task, "commands", 6144, NULL, 5, NULL);
}
