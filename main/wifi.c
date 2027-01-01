#include "wifi.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#define CONNECTED BIT0
#define RETRY_MS 1000
#define WEAK (-67)         // dBm; only then is it worth looking for another access point
#define CLEARLY_STRONGER 10 // dB
#define LOOK_EVERY_MS 300000
#define LOOK_LIFTED_MS 10000 // after the remote was moved, so perhaps carried to another room
#define RECORDS_MAX 12

#define SETUP_WANTED 0x5E70B007

static const char *TAG = "wifi";
// Survives a restart by the software but not the RST button, which so leaves the setup.
static RTC_NOINIT_ATTR uint32_t setup_wanted;
static bool saved;
static EventGroupHandle_t events;
static char ssid[33];
static volatile int drops, drop_reason;
static wifi_config_t any_ap, one_ap; // the network, and a certain access point of it
static esp_timer_handle_t retry;
static volatile bool looking, moving, used, lifted;
static bool resting;
static int failures;
static int64_t looked_at;

static void connect(void *arg)
{
    esp_wifi_connect();
}

// The answer to a look around: changes to another access point if it is clearly stronger.
static void compare(void)
{
    static wifi_ap_record_t found[RECORDS_MAX];
    uint16_t count = RECORDS_MAX;
    wifi_ap_record_t now;
    looking = false;
    if (esp_wifi_scan_get_ap_records(&count, found) != ESP_OK || esp_wifi_sta_get_ap_info(&now) != ESP_OK) return;
    int signal = now.rssi;
    const wifi_ap_record_t *best = NULL;
    for (int i = 0; i < count; i++) {
        if (!memcmp(found[i].bssid, now.bssid, 6)) signal = found[i].rssi > signal ? found[i].rssi : signal;
        else if (!best || found[i].rssi > best->rssi) best = &found[i];
    }
    ESP_LOGI(TAG, "signal %d, best other access point %d", signal, best ? best->rssi : 0);
    if (!best || best->rssi < signal + CLEARLY_STRONGER) return;
    if (used) {
        lifted = true; // not now; look again soon
        return;
    }
    ESP_LOGI(TAG, "moving to it");
    one_ap = any_ap;
    one_ap.sta.bssid_set = true;
    memcpy(one_ap.sta.bssid, best->bssid, 6);
    one_ap.sta.channel = best->primary;
    one_ap.sta.scan_method = WIFI_FAST_SCAN; // only that channel
    one_ap.sta.failure_retry_cnt = 1;
    moving = true;
    if (esp_wifi_disconnect() != ESP_OK) moving = false; // on_event does the rest
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *e = data;
        ESP_LOGW(TAG, "disconnected, reason %d", e->reason);
        xEventGroupClearBits(events, CONNECTED);
        looking = false;
        if (e->reason == WIFI_REASON_ROAMING) return; // as the router suggested; already connecting
        if (moving) {
            moving = false;
            esp_wifi_set_config(WIFI_IF_STA, &one_ap);
            esp_wifi_connect();
            return;
        }
        drops++;
        drop_reason = e->reason;
        esp_wifi_set_config(WIFI_IF_STA, &any_ap);
        if (failures++) esp_timer_start_once(retry, RETRY_MS * 1000);
        else esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        if (looking) compare();
        esp_wifi_clear_ap_list();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "connected, signal %d", wifi_signal());
        failures = 0;
        xEventGroupSetBits(events, CONNECTED);
    }
}

bool wifi_start(void)
{
    events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));

    // The Wi-Fi driver keeps the network name and password in flash itself.
    ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA, &any_ap));
    saved = any_ap.sta.ssid[0];
    bool setup = setup_wanted == SETUP_WANTED;
    setup_wanted = 0;
    if (!saved || setup) return false;
    memcpy(ssid, any_ap.sta.ssid, 32);
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)); // what follows isn't to be remembered

    const esp_timer_create_args_t timer = {.callback = connect, .name = "wifi retry"};
    ESP_ERROR_CHECK(esp_timer_create(&timer, &retry));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    // Several access points can share the network name. By default the first one heard is used, even
    // if it is far away; this compares them all and takes the strongest.
    any_ap.sta.channel = 0;
    any_ap.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    any_ap.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    // 802.11k/v: lets the router suggest a better access point.
    any_ap.sta.rm_enabled = true;
    any_ap.sta.btm_enabled = true;
    // After a restart it often refuses the first attempt, as if we were still connected.
    any_ap.sta.failure_retry_cnt = 5;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &any_ap));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE); // quick reactions
    return true;
}

void wifi_lifted(void)
{
    lifted = true;
}

void wifi_check(bool in_use, bool rest)
{
    used = in_use;
    if (rest != resting && esp_wifi_set_ps(rest ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE) == ESP_OK) resting = rest;
    if (in_use || looking || moving || !wifi_is_connected()) return;
    int64_t now = esp_timer_get_time() / 1000;
    if (now - looked_at < (lifted ? LOOK_LIFTED_MS : LOOK_EVERY_MS)) return;
    looked_at = now;
    lifted = false;
    int signal = wifi_signal();
    if (!signal || signal >= WEAK) return;
    const wifi_scan_config_t scan = {.ssid = (uint8_t *)ssid}; // returns to our own channel in between
    looking = true;
    if (esp_wifi_scan_start(&scan, false) != ESP_OK) looking = false;
}

void wifi_wait_connected(void)
{
    xEventGroupWaitBits(events, CONNECTED, false, true, portMAX_DELAY);
}

bool wifi_is_connected(void)
{
    return xEventGroupGetBits(events) & CONNECTED;
}

const char *wifi_ssid(void)
{
    return ssid;
}

int wifi_signal(void)
{
    int rssi = 0;
    return esp_wifi_sta_get_rssi(&rssi) == ESP_OK ? rssi : 0;
}

int wifi_drops(int *reason)
{
    *reason = drop_reason;
    return drops;
}

bool wifi_is_saved(void)
{
    return saved;
}

void wifi_setup_and_restart(void)
{
    setup_wanted = SETUP_WANTED;
    esp_restart();
}
