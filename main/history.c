#include "history.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"

#define ENTRIES 10
#define ENTRY_SIZE 120
#define MAX_PER_START 50 // spares the flash if something fails over and over

static const char *TAG = "history";

static void key_of(char key[8], unsigned number)
{
    snprintf(key, 8, "e%u", number % ENTRIES);
}

void history_add(const char *format, ...)
{
    static int added;
    char entry[ENTRY_SIZE], key[8];
    int64_t s = esp_timer_get_time() / 1000000;
    int n = snprintf(entry, sizeof entry, "%d:%02d:%02d after start: ", (int)(s / 3600), (int)(s / 60 % 60),
                     (int)(s % 60));
    va_list args;
    va_start(args, format);
    vsnprintf(entry + n, sizeof entry - n, format, args);
    va_end(args);
    ESP_LOGW(TAG, "%s", entry);

    nvs_handle_t nvs;
    if (added++ >= MAX_PER_START || nvs_open("history", NVS_READWRITE, &nvs) != ESP_OK) return;
    uint32_t next = 0;
    nvs_get_u32(nvs, "next", &next);
    key_of(key, next);
    nvs_set_str(nvs, key, entry);
    nvs_set_u32(nvs, "next", next + 1);
    nvs_commit(nvs);
    nvs_close(nvs);
}

void history_start(void)
{
    nvs_handle_t nvs;
    if (nvs_open("history", NVS_READONLY, &nvs) == ESP_OK) {
        uint32_t next = 0;
        nvs_get_u32(nvs, "next", &next);
        for (uint32_t i = next > ENTRIES ? next - ENTRIES : 0; i < next; i++) {
            char entry[ENTRY_SIZE], key[8];
            size_t size = sizeof entry;
            key_of(key, i);
            if (nvs_get_str(nvs, key, entry, &size) == ESP_OK) ESP_LOGI(TAG, "#%u %s", (unsigned)i, entry);
        }
        nvs_close(nvs);
    }
    esp_reset_reason_t reason = esp_reset_reason();
    if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT ||
        reason == ESP_RST_WDT || reason == ESP_RST_BROWNOUT)
        history_add("started because of a crash or power dip, reason %d", reason);
}
