// net.h: Wi-Fi (STA, esp_wifi_remote 経由で C6) + LX200 TCP サーバー。net_check と同じ。 ※実機未確認
#pragma once
#include <sys/socket.h>
#include <netinet/in.h>
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "lx200.h"

static lx200_t net_lx;
static SemaphoreHandle_t net_mu;
static EventGroupHandle_t net_eg;
static volatile int net_sta_giveup;
static volatile int net_sync_req;               // SkySafari の Sync が届いた (main が消費する)
static double net_sync_ra, net_sync_dec;        // 目標 (J2000, 度)
#define NET_GOT_IP BIT0

static double net_epoch_from_build(void) {   // __DATE__ ("Dec  2 2026") → 十進年
    static const char *mon = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char m[4] = { 0 }; int d, y; sscanf(__DATE__, "%3s %d %d", m, &d, &y);
    const char *p = strstr(mon, m); int mi = p ? (int)(p - mon) / 3 : 0;
    return y + (mi * 30.4 + d) / 365.25;
}

// 解いた位置 (J2000, 度) を LX200 側に渡す。GoTo 目標に 1° 以内に来たら GoTo 完了にする。
static void net_publish(double ra, double dec, int valid) {
    xSemaphoreTake(net_mu, portMAX_DELAY);
    lx200_set_position(&net_lx, ra, dec, valid);
    if (valid && net_lx.slew_active) {
        double dr = (ra - net_lx.slew_ra) * cos(dec * M_PI / 180.0), dd = dec - net_lx.slew_dec;
        if (dr > 180) dr -= 360;
        if (dr < -180) dr += 360;
        if (sqrt(dr * dr + dd * dd) < 1.0) net_lx.slew_active = 0;
    }
    xSemaphoreGive(net_mu);
}

static void net_on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) { if (!net_sta_giveup) esp_wifi_connect(); }
    else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = data; ESP_LOGI("net", "AP: 端末が接続 " MACSTR, MAC2STR(e->mac));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = data; ESP_LOGI("net", "AP: 端末が切断 " MACSTR, MAC2STR(e->mac));
    }
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI("net", "got IP: " IPSTR "  port %d", IP2STR(&e->ip_info.ip), CONFIG_EF_PORT);
        xEventGroupSetBits(net_eg, NET_GOT_IP);
    }
}

static void net_lx_task(void *arg) {
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(CONFIG_EF_PORT);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) < 0 || listen(ls, 4) < 0) { ESP_LOGE("net", "bind/listen failed"); vTaskDelete(NULL); }
    for (;;) {
        int c = accept(ls, NULL, NULL); if (c < 0) continue;
        char in[256], out[512];
        for (;;) {
            int n = recv(c, in, sizeof in, 0); if (n <= 0) break;
            xSemaphoreTake(net_mu, portMAX_DELAY);
            int m = lx200_process_stream(&net_lx, in, n, out, sizeof out);
            if (net_lx.sync_pending) { ESP_LOGI("net", "[sync] RA=%.4f Dec=%.4f", net_lx.sync_ra, net_lx.sync_dec); net_sync_ra = net_lx.sync_ra; net_sync_dec = net_lx.sync_dec; net_sync_req = 1; net_lx.sync_pending = 0; }
            xSemaphoreGive(net_mu);
            if (m > 0) send(c, out, m, 0);
        }
        close(c);
    }
}

// ファインダー自身が Wi-Fi を出す (SoftAP)。 SkySafari は このアクセスポイントに繋ぎ、 192.168.4.1:ポート に接続する。
static void net_start_ap(void) {
    wifi_config_t ap = { 0 };
    strlcpy((char *)ap.ap.ssid, CONFIG_EF_AP_SSID, sizeof ap.ap.ssid);
    ap.ap.ssid_len = strlen(CONFIG_EF_AP_SSID);
    ap.ap.channel = CONFIG_EF_AP_CHANNEL;
    ap.ap.max_connection = 4;
    if (strlen(CONFIG_EF_AP_PASS) >= 8) { strlcpy((char *)ap.ap.password, CONFIG_EF_AP_PASS, sizeof ap.ap.password); ap.ap.authmode = WIFI_AUTH_WPA2_PSK; }
    else ap.ap.authmode = WIFI_AUTH_OPEN;
    esp_wifi_set_mode(WIFI_MODE_AP); esp_wifi_set_config(WIFI_IF_AP, &ap); esp_wifi_start();
    ESP_LOGI("net", "AP 開始: SSID=\"%s\" %s  → SkySafari は 192.168.4.1 ポート %d", CONFIG_EF_AP_SSID,
             ap.ap.authmode == WIFI_AUTH_OPEN ? "(パスワードなし)" : "(WPA2)", CONFIG_EF_PORT);
}

static int net_start_sta(int timeout_ms) {
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, CONFIG_EF_WIFI_SSID, sizeof cfg.sta.ssid);
    strlcpy((char *)cfg.sta.password, CONFIG_EF_WIFI_PASS, sizeof cfg.sta.password);
    esp_wifi_set_mode(WIFI_MODE_STA); esp_wifi_set_config(WIFI_IF_STA, &cfg); esp_wifi_start();
    EventBits_t b = xEventGroupWaitBits(net_eg, NET_GOT_IP, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return (b & NET_GOT_IP) ? 0 : -2;
}

// 設定 (menuconfig の efinder → Wi-Fi の動作) に従って Wi-Fi を起動し、LX200 サーバーを立てる。
// 戻り値 0: 接続/AP 開始に成功。 0 以外でもカメラ側は動かせる。
static int net_start(int timeout_ms) {
    net_mu = xSemaphoreCreateMutex();
    lx200_init(&net_lx, net_epoch_from_build()); lx200_set_position(&net_lx, 0, 0, 0);
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }
    net_eg = xEventGroupCreate();
    esp_netif_init(); esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta(); esp_netif_create_default_wifi_ap();
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&wc) != ESP_OK) return -1;
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, net_on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, net_on_event, NULL);
    xTaskCreate(net_lx_task, "lx200", 6144, NULL, 5, NULL);   // 接続前でも bind は成功する
    int rc = 0;
#if CONFIG_EF_WIFI_MODE_AP
    net_start_ap();
#elif CONFIG_EF_WIFI_MODE_STA
    rc = net_start_sta(timeout_ms);
#else   // STA を試し、 繋がらなければ AP にする
    rc = net_start_sta(timeout_ms);
    if (rc) { ESP_LOGW("net", "STA に繋がらない → AP にする"); net_sta_giveup = 1; esp_wifi_stop(); net_start_ap(); rc = 0; }
#endif
    return rc;
}
