// Bluetooth LE through the ESP32-C6 (PAPP OS 0.5.0, 2026-12-12).
// The P4 has no radio. esp_hosted 3.x carries HCI over the same SDIO link as Wi-Fi: the C6 runs the controller
// (coprocessor built with CONFIG_ESP_HOSTED_CP_FEAT_BT), NimBLE's host runs here. This file brings the host up and
// offers a passive scan, which is the proof that the whole chain works. No service is advertised yet.
#include "ble.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "esp_hosted_bt_host_stack.h"

static const char *TAG = "ble";
static volatile bool s_ready, s_scan;
static char s_addr[18];
static uint8_t s_own;
#define SEEN_MAX 96
static uint8_t s_mac[SEEN_MAX][6];
static volatile int s_n = -1;
static int s_best = -127;

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &s_own);
    uint8_t a[6] = {0};
    if (rc == 0) rc = ble_hs_id_copy_addr(s_own, a, NULL);
    if (rc != 0) { ESP_LOGE(TAG, "no address (rc %d)", rc); return; }
    snprintf(s_addr, sizeof s_addr, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
    s_ready = true;
    ESP_LOGI(TAG, "ready: host in sync with the C6 controller, address %s", s_addr);
}
static void on_reset(int reason) { s_ready = false; ESP_LOGW(TAG, "controller reset (reason %d)", reason); }
static void host_task(void *p) { nimble_port_run(); nimble_port_freertos_deinit(); }

void ble_start(void)
{
    esp_hosted_bt_host_stack_cfg_t bt = ESP_HOSTED_BT_HOST_STACK_CONFIG_DEFAULT();
    esp_err_t e = esp_hosted_bt_host_stack_setup(&bt);
    if (e != ESP_OK) { ESP_LOGW(TAG, "off: the C6 did not start a Bluetooth controller (%s)", esp_err_to_name(e)); return; }
    if ((e = nimble_port_init()) != ESP_OK) { ESP_LOGE(TAG, "nimble_port_init: %s", esp_err_to_name(e)); return; }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gap_device_name_set("PAPP-Tab5");
    nimble_port_freertos_init(host_task);
    ESP_LOGI(TAG, "host started, waiting for the controller");
}

static int on_gap(struct ble_gap_event *ev, void *arg)
{
    if (ev->type == BLE_GAP_EVENT_DISC) {
        const uint8_t *m = ev->disc.addr.val;
        int n = s_n;
        for (int i = 0; i < n; i++) if (!memcmp(s_mac[i], m, 6)) return 0;
        if (n < SEEN_MAX) { memcpy(s_mac[n], m, 6); s_n = n + 1; }
        if (ev->disc.rssi > s_best) s_best = ev->disc.rssi;
    } else if (ev->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        s_scan = false;
        ESP_LOGI(TAG, "scan done: %d advertisers%s, strongest %d dBm", s_n, s_n >= SEEN_MAX ? " (list full)" : "", s_best);
    }
    return 0;
}

int ble_scan(int seconds)
{
    if (!s_ready) { ESP_LOGW(TAG, "scan: Bluetooth is not ready"); return -1; }
    if (s_scan) return -2;
    if (seconds < 1) seconds = 5;
    if (seconds > 30) seconds = 30;
    struct ble_gap_disc_params p = { .passive = 1, .filter_duplicates = 0, .itvl = 0, .window = 0 };
    s_n = 0; s_best = -127; s_scan = true;
    int rc = ble_gap_disc(s_own, seconds * 1000, &p, on_gap, NULL);
    if (rc != 0) { s_scan = false; s_n = -1; ESP_LOGE(TAG, "scan refused (rc %d)", rc); return -3; }
    ESP_LOGI(TAG, "scan started, %d s, passive", seconds);
    return 0;
}
bool ble_ready(void) { return s_ready; }
const char *ble_addr(void) { return s_ready ? s_addr : ""; }
int ble_seen(void) { return s_n; }
bool ble_scanning(void) { return s_scan; }
