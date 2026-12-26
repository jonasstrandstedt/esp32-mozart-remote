#include "wifi.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#define CONNECTED BIT0

static const char *TAG = "wifi";
static EventGroupHandle_t events;
static char ssid[33];
static volatile int drops, drop_reason;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *e = data;
        ESP_LOGW(TAG, "disconnected, reason %d", e->reason);
        drops++;
        drop_reason = e->reason;
        xEventGroupClearBits(events, CONNECTED);
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "connected");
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
    wifi_config_t cfg = {0};
    ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA, &cfg));
    if (!cfg.sta.ssid[0]) return false;
    memcpy(ssid, cfg.sta.ssid, 32);

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    // Several access points can share the network name. By default the first one heard is used, even
    // if it is far away; this compares them all and takes the strongest.
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    // After a restart it often refuses the first attempt, as if we were still connected.
    cfg.sta.failure_retry_cnt = 5;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE); // USB powered: prefer quick reactions
    return true;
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

void wifi_forget_and_restart(void)
{
    esp_wifi_restore();
    esp_restart();
}
