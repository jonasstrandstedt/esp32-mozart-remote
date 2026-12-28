// Wi-Fi setup page. Phones open it by themselves after joining, because every DNS name
// resolves to the remote and every unknown page redirects to the form.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "wifi.h"

#define MAX_NETWORKS 16

static const char *TAG = "portal";
static wifi_ap_record_t networks[MAX_NETWORKS];
static uint16_t network_count = MAX_NETWORKS;

static const char PAGE_TOP[] =
    "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>esp32-mozart-remote</title><style>body{font:18px system-ui;max-width:24em;margin:2em auto;padding:0 1em}"
    "input,button{font:inherit;width:100%;box-sizing:border-box;padding:.6em;margin:.3em 0 1em}</style>"
    "<h1>esp32-mozart-remote</h1><form method=post action=/save><label>Wi-Fi network (2.4 GHz)"
    "<input name=ssid list=nets maxlength=32 required autocapitalize=off autocorrect=off>"
    "</label><datalist id=nets>";
static const char PAGE_BOTTOM[] =
    "</datalist><label>Password<input name=pass type=password maxlength=63></label>"
    "<button>Save</button></form>";

static void send_escaped(httpd_req_t *req, const char *s)
{
    char out[8];
    for (; *s; s++) {
        if (strchr("<>&'\"", *s)) snprintf(out, sizeof out, "&#%d;", *s);
        else snprintf(out, sizeof out, "%c", *s);
        httpd_resp_sendstr_chunk(req, out);
    }
}

static esp_err_t get_form(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, PAGE_TOP);
    for (int i = 0; i < network_count; i++) {
        if (!networks[i].ssid[0]) continue;
        httpd_resp_sendstr_chunk(req, "<option value='");
        send_escaped(req, (const char *)networks[i].ssid);
        httpd_resp_sendstr_chunk(req, "'>");
    }
    httpd_resp_sendstr_chunk(req, PAGE_BOTTOM);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static void url_decode(char *s)
{
    char *out = s;
    for (; *s; s++) {
        unsigned value;
        if (*s == '+') {
            *out++ = ' ';
        } else if (*s == '%' && sscanf(s + 1, "%2x", &value) == 1) {
            *out++ = (char)value;
            s += 2;
        } else {
            *out++ = *s;
        }
    }
    *out = '\0';
}

static void restart(void *arg)
{
    esp_restart();
}

static esp_err_t post_save(httpd_req_t *req)
{
    char body[512], ssid[3 * 32 + 1], pass[3 * 63 + 1] = "";
    size_t got = 0;
    if (req->content_len >= sizeof body)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Too long");
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    body[got] = '\0';
    if (httpd_query_key_value(body, "ssid", ssid, sizeof ssid) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Network name missing");
    httpd_query_key_value(body, "pass", pass, sizeof pass);
    url_decode(ssid);
    url_decode(pass);
    if (!ssid[0] || strlen(ssid) > 32 || strlen(pass) > 63)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad name or password");

    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, ssid, strlen(ssid));
    memcpy(cfg.sta.password, pass, strlen(pass));
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN; // pick the strongest access point
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save");

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req, "<meta name=viewport content='width=device-width'><h1>Saved</h1>"
                            "<p>The remote restarts and joins your Wi-Fi.");
    static esp_timer_handle_t timer;
    const esp_timer_create_args_t args = {.callback = restart, .name = "restart"};
    if (!timer && esp_timer_create(&args, &timer) == ESP_OK) esp_timer_start_once(timer, 1500000);
    return ESP_OK;
}

static esp_err_t redirect(httpd_req_t *req, httpd_err_code_t err)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_sendstr(req, "esp32-mozart-remote setup"); // iOS wants a non-empty body
}

// Answers every A question with 192.168.4.1.
static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr = {
        .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof addr) < 0) {
        ESP_LOGE(TAG, "no DNS socket");
        vTaskDelete(NULL);
    }
    for (;;) {
        uint8_t buf[512];
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        int len = recvfrom(sock, buf, sizeof buf - 16, 0, (struct sockaddr *)&from, &from_len);
        if (len < 12 || (buf[2] & 0x80)) continue;

        int end = 12; // skip the first question's name, type and class
        while (end < len && buf[end]) end += buf[end] + 1;
        end += 5;
        if (end > len) continue;
        bool is_a = buf[end - 4] == 0 && buf[end - 3] == 1;

        buf[2] = 0x84; // authoritative answer
        buf[3] = 0;
        memset(buf + 4, 0, 8);
        buf[5] = 1;                 // one question
        if (is_a) {
            static const uint8_t answer[16] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 192, 168, 4, 1};
            buf[7] = 1;             // one answer
            memcpy(buf + end, answer, sizeof answer);
            end += sizeof answer;
        }
        sendto(sock, buf, end, 0, (struct sockaddr *)&from, from_len);
    }
}

void portal_start(char ssid[33], char password[16])
{
    // Fresh password every time; no look-alike characters.
    static const char letters[] = "abcdefghjkmnpqrstuvwxyz23456789";
    for (int i = 0; i < 8; i++) password[i] = letters[esp_random() % (sizeof letters - 1)];
    password[8] = '\0';
    strcpy(ssid, "esp32-mozart-remote");

    esp_netif_create_default_wifi_ap(); // 192.168.4.1
    wifi_config_t cfg = {.ap = {.max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK}};
    strcpy((char *)cfg.ap.ssid, ssid);
    strcpy((char *)cfg.ap.password, password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    if (esp_wifi_scan_start(NULL, true) != ESP_OK ||
        esp_wifi_scan_get_ap_records(&network_count, networks) != ESP_OK)
        network_count = 0;
    ESP_LOGI(TAG, "setup mode, %d networks nearby", network_count);

    xTaskCreate(dns_task, "dns", 4096, NULL, 4, NULL);

    httpd_handle_t server;
    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.stack_size = 6144;
    http.lru_purge_enable = true;
    ESP_ERROR_CHECK(httpd_start(&server, &http));
    const httpd_uri_t form = {.uri = "/", .method = HTTP_GET, .handler = get_form};
    const httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = post_save};
    httpd_register_uri_handler(server, &form);
    httpd_register_uri_handler(server, &save);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, redirect);
}
