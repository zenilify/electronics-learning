// Unit NFC driver task for PAPP OS: M5Unit-NFC (M5UnitUnified, ESP-IDF native) on a dedicated I2C bus.
// Lane CriptoUNAM x Bitget demo, 2026-12-14. Polls NFC-A every 400 ms; one log line per new placement:
//   I nfc: tag <uid> <type>
// The Tangem demo needs ISO 14443-4 (type shows ISO14443-4 / "T=CL"); reading its public data is a later step.
#include "nfc_unit.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <M5UnitUnified.h>
#include <M5UnitUnifiedNFC.h>
extern "C" bool usbport_ext5v(bool on, bool save);

static const char *TAG = "nfc";
static constexpr gpio_num_t NFC_SDA = GPIO_NUM_53, NFC_SCL = GPIO_NUM_54;   // Tab5 Port A (yellow / white)

static m5::unit::UnitUnified s_units;
static m5::unit::UnitNFC s_unit{};
static m5::nfc::NFCLayerA s_nfc_a{s_unit};
static SemaphoreHandle_t s_mx;
static nfc_state_t s_st;
static bool s_started;
static i2c_master_bus_handle_t s_bus;

static uint32_t now_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

static void task(void *)
{
    char last[32] = "";
    for (;;) {
        s_units.update();
        m5::nfc::a::PICC u{};
        if (s_nfc_a.detect(u, 100)) {
            s_nfc_a.identify(u);
            const std::string id = u.uidAsString(), ty = u.typeAsString();
            bool fresh = strcmp(id.c_str(), last) != 0;
            xSemaphoreTake(s_mx, portMAX_DELAY);
            strlcpy(s_st.uid, id.c_str(), sizeof s_st.uid);
            strlcpy(s_st.type, ty.c_str(), sizeof s_st.type);
            s_st.seen_ms = now_ms(); s_st.in_field = true;
            if (fresh) s_st.count++;
            xSemaphoreGive(s_mx);
            if (fresh) { ESP_LOGI(TAG, "tag %s %s", id.c_str(), ty.c_str()); strlcpy(last, id.c_str(), sizeof last); }
            s_nfc_a.deactivate();
        } else {
            xSemaphoreTake(s_mx, portMAX_DELAY);
            if (s_st.in_field && now_ms() - s_st.seen_ms > 1500) { s_st.in_field = false; last[0] = 0; }
            xSemaphoreGive(s_mx);
        }
        vTaskDelay(pdMS_TO_TICKS(400));
    }
}

extern "C" void nfc_unit_start(void)
{
    if (s_started) return;
    s_started = true;
    s_mx = xSemaphoreCreateMutex();
    usbport_ext5v(true, false);                 // Grove 5 V, this boot only
    vTaskDelay(pdMS_TO_TICKS(300));             // ST25R3916 oscillator + the unit's regulator
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0;   // I2C_NUM_1 = BSP internal bus; I2C_NUM_0 is free unless NVS kbd=1 (Ext.Port1 keyboard) bc.sda_io_num = NFC_SDA; bc.scl_io_num = NFC_SCL;
    bc.clk_source = I2C_CLK_SRC_DEFAULT; bc.glitch_ignore_cnt = 7; bc.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t bus = nullptr;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) { ESP_LOGW(TAG, "Port A I2C bus init failed (no free I2C controller?)"); return; }
    s_bus = bus;
    bool found = false;
    for (int i = 0; i < 10 && !found; i++) { found = i2c_master_probe(bus, 0x50, 50) == ESP_OK; if (!found) vTaskDelay(pdMS_TO_TICKS(100)); }
    if (!found) { ESP_LOGI(TAG, "no Unit NFC at 0x50 on Port A (G53 SDA / G54 SCL); console: nfc scan"); nfc_unit_scan(); return; }
    if (!s_units.add(s_unit, bus, I2C_NUM_0, NFC_SDA, NFC_SCL) || !s_units.begin()) {
        ESP_LOGW(TAG, "Unit NFC at 0x50 answered but M5UnitUnified begin failed");
        return;
    }
    s_st.present = true;
    ESP_LOGI(TAG, "Unit NFC ready on Port A (G53/G54)");
    xTaskCreate(task, "nfc", 6144, nullptr, 3, nullptr);
}

extern "C" void nfc_unit_scan(void)
{
    if (!s_bus) { ESP_LOGI(TAG, "scan: no bus"); return; }
    char b[200]; int n = 0; b[0] = 0;
    for (int a = 0x08; a < 0x78; a++)
        if (i2c_master_probe(s_bus, a, 20) == ESP_OK) n += snprintf(b + n, sizeof b - n, " %02X", a);
    ESP_LOGI(TAG, "scan Port A (SDA %d SCL %d):%s", NFC_SDA, NFC_SCL, n ? b : " nothing answers");
}

// Diagnostic: rebuild the Port A bus with SDA/SCL swapped (54/53) and scan, then put it back.
extern "C" void nfc_unit_scan_swapped(void)
{
    if (s_st.present) { ESP_LOGI(TAG, "swap scan: unit already running, skipped"); return; }
    if (s_bus) { i2c_del_master_bus(s_bus); s_bus = nullptr; }
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0; bc.sda_io_num = NFC_SCL; bc.scl_io_num = NFC_SDA;
    bc.clk_source = I2C_CLK_SRC_DEFAULT; bc.glitch_ignore_cnt = 7; bc.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t b = nullptr;
    if (i2c_new_master_bus(&bc, &b) == ESP_OK) {
        char out[200]; int n = 0; out[0] = 0;
        for (int a = 0x08; a < 0x78; a++)
            if (i2c_master_probe(b, a, 20) == ESP_OK) n += snprintf(out + n, sizeof out - n, " %02X", a);
        ESP_LOGI(TAG, "scan swapped (SDA %d SCL %d):%s", NFC_SCL, NFC_SDA, n ? out : " nothing answers");
        i2c_del_master_bus(b);
    }
    bc.sda_io_num = NFC_SDA; bc.scl_io_num = NFC_SCL;
    i2c_new_master_bus(&bc, &s_bus);
}

extern "C" void nfc_unit_state(nfc_state_t *out)
{
    if (!s_mx) { memset(out, 0, sizeof *out); return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_st;
    if (out->in_field && now_ms() - out->seen_ms > 1500) out->in_field = false;
    xSemaphoreGive(s_mx);
}
