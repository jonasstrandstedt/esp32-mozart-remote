#include "cover.h"

#include <string.h>
#include <sys/param.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "picture.h"
#include "player.h"
#include "ui.h"

#define REDIRECTS 3
#define TLS_MEMORY 45000 // free, for a secure connection

static const char *TAG = "cover";
static SemaphoreHandle_t lock; // for the next three
static char wanted[ART_MAX];
static unsigned wishes; // counted, as the same address can be wanted again
static bool running;
static cover_ready_t ready;
static uint16_t pixels[UI_COVER * UI_COVER];

static size_t read_http(void *http, uint8_t *buf, size_t len)
{
    uint8_t skipped[64];
    size_t got = 0;
    while (got < len) {
        size_t part = buf ? len - got : MIN(len - got, sizeof skipped);
        int n = esp_http_client_read(http, (char *)(buf ? buf + got : skipped), part);
        if (n <= 0) break;
        got += n;
    }
    return got;
}

static bool fetch(const char *url, int *w, int *h)
{
    const esp_http_client_config_t cfg = {
        .url = url, .timeout_ms = 3000, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 1024,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t http = esp_http_client_init(&cfg);
    if (!http) return false;
    int status = 0;
    bool ok = false;
    for (int i = 0; i <= REDIRECTS; i++) {
        if (esp_http_client_get_transport_type(http) == HTTP_TRANSPORT_OVER_SSL && esp_get_free_heap_size() < TLS_MEMORY) {
            ESP_LOGW(TAG, "not enough memory for a secure connection");
            break;
        }
        if (esp_http_client_open(http, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(http);
        status = esp_http_client_get_status_code(http);
        if (status < 300 || status >= 400) break;
        if (esp_http_client_set_redirection(http) != ESP_OK) break;
        esp_http_client_close(http);
    }
    if (status == 200) ok = picture_decode(read_http, http, pixels, UI_COVER, w, h);
    esp_http_client_cleanup(http);
    return ok;
}

// Covers are public, so a plain connection is tried first: a secure one takes half the free memory.
static void cover_task(void *arg)
{
    static char url[ART_MAX], plain[ART_MAX];
    static unsigned done;
    for (;;) {
        xSemaphoreTake(lock, portMAX_DELAY);
        bool more = done != wishes;
        done = wishes;
        strcpy(url, wanted);
        running = more;
        xSemaphoreGive(lock);
        if (!more) break;

        int w = 0, h = 0;
        int64_t start = esp_timer_get_time();
        bool ok = false, secure = !strncmp(url, "https://", 8);
        if (secure) {
            snprintf(plain, sizeof plain, "http://%s", url + 8);
            ok = fetch(plain, &w, &h);
        }
        if (!ok) ok = fetch(url, &w, &h);
        ESP_LOGI(TAG, "%s %dx%d in %d ms, lowest memory %u", ok ? "got" : "no", w, h,
                 (int)((esp_timer_get_time() - start) / 1000), (unsigned)esp_get_minimum_free_heap_size());

        xSemaphoreTake(lock, portMAX_DELAY);
        bool current = done == wishes;
        xSemaphoreGive(lock);
        if (current) ready(url, ok ? pixels : NULL, w, h);
    }
    vTaskDelete(NULL);
}

void cover_start(cover_ready_t callback)
{
    ready = callback;
    lock = xSemaphoreCreateMutex();
}

void cover_want(const char *url)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(wanted, url, sizeof wanted);
    wishes++;
    if (!running) running = xTaskCreate(cover_task, "cover", 7168, NULL, 2, NULL) == pdPASS;
    xSemaphoreGive(lock);
}
