// Registro bench (2026-11-29): does this Tab5 do what the NFC labour clock needs?
//   1. screen  - colour bars + text (panel / BSP display path, same BSP as PAPP 0.4.6)
//   2. touch   - every press counted, last point shown and logged
//   3. Port A  - Grove 5 V on (expander 0x43 pin 2), I2C scan 0x08..0x77 on GPIO 53/54, both pin orders
//   4. NFC     - if a device answers at 0x50 (Unit NFC U216 = ST25R3916), read its IC identity register 0x3F
//                (expected ic_type bits 7:3 = 0b00101 -> value 0x28..0x2F). Reading a card comes later.
// Console lines start with "BENCH " so a read-only console reader can grep them.
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "driver/i2c_master.h"
#include "bsp/m5stack_tab5.h"

static const char *TAG = "bench";
#define PORTA_A 53
#define PORTA_B 54
#define NFC_ADDR 0x50

static lv_obj_t *s_touch, *s_porta, *s_nfc;
static volatile uint32_t s_presses;
static volatile int s_x = -1, s_y = -1;
static char s_porta_txt[320] = "Port A: scanning...";
static char s_nfc_txt[96] = "NFC: -";

static void on_press(lv_event_t *e)
{
    lv_point_t p;
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_indev_get_point(in, &p);
    s_presses++; s_x = p.x; s_y = p.y;
    lv_label_set_text_fmt(s_touch, "Touch: %lu presses, last x=%d y=%d", (unsigned long)s_presses, s_x, s_y);
    ESP_LOGI(TAG, "BENCH touch n=%lu x=%d y=%d", (unsigned long)s_presses, s_x, s_y);
}

// touch diagnostics: counted at the input device itself (no object hit-testing involved) and by polling its state
static volatile uint32_t s_indev_press, s_poll_pressed;
static void on_indev(lv_event_t *e) { s_indev_press++; }
static void poll_cb(lv_timer_t *t)
{
    lv_indev_t *in = bsp_display_get_input_dev();
    if (in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) s_poll_pressed++;
}
static void sysbus_list(char *out, size_t n)
{
    out[0] = 0; int k = 0;
    i2c_master_bus_handle_t b = bsp_i2c_get_handle();
    if (!b) { snprintf(out, n, "no handle"); return; }
    for (int a = 0x08; a <= 0x77; a++)
        if (i2c_master_probe(b, a, 20) == ESP_OK) { size_t l = strlen(out); snprintf(out + l, n - l, "%s%02X", k++ ? " " : "", a); }
}

static void build_ui(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0E1626), 0);
    lv_obj_add_flag(scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr, on_press, LV_EVENT_PRESSED, NULL);

    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_40, 0);
    lv_obj_set_style_text_color(t, lv_color_white(), 0);
    lv_label_set_text(t, "Registro - bench Tab5");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 30, 24);

    static const uint32_t bars[] = { 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF, 0x808080, 0x000000 };
    int w = (lv_display_get_horizontal_resolution(NULL) - 60) / 6;
    for (int i = 0; i < 6; i++) {
        lv_obj_t *b = lv_obj_create(scr);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(b, w, 90);
        lv_obj_set_style_radius(b, 0, 0);
        lv_obj_set_style_border_width(b, i == 5 ? 2 : 0, 0);
        lv_obj_set_style_border_color(b, lv_color_white(), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(bars[i]), 0);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, 30 + i * w, 100);
    }
    lv_obj_t *lbls[3];
    for (int i = 0; i < 3; i++) {
        lbls[i] = lv_label_create(scr);
        lv_obj_set_style_text_color(lbls[i], lv_color_hex(0xC9D2E0), 0);
        lv_obj_set_width(lbls[i], lv_display_get_horizontal_resolution(NULL) - 60);
        lv_obj_align(lbls[i], LV_ALIGN_TOP_LEFT, 30, 230 + i * 70);
    }
    s_touch = lbls[0]; s_porta = lbls[1]; s_nfc = lbls[2];
    lv_label_set_text(s_touch, "Touch: tap anywhere");
    lv_label_set_text(s_porta, s_porta_txt);
    lv_label_set_text(s_nfc, s_nfc_txt);

    uint8_t mac[6]; esp_read_mac(mac, ESP_MAC_BASE);
    lv_obj_t *f = lv_label_create(scr);
    lv_obj_set_style_text_color(f, lv_color_hex(0x8A93A6), 0);
    lv_label_set_text_fmt(f, "MAC %02X:%02X:%02X:%02X:%02X:%02X  -  %ldx%ld",
                          mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                          (long)lv_display_get_horizontal_resolution(NULL), (long)lv_display_get_vertical_resolution(NULL));
    lv_obj_align(f, LV_ALIGN_BOTTOM_LEFT, 30, -20);
}

static bool ext5v_on(void)
{
    esp_io_expander_handle_t ex = bsp_io_expander_init();
    if (!ex) return false;
    esp_err_t e = esp_io_expander_set_dir(ex, IO_EXPANDER_PIN_NUM_2, IO_EXPANDER_OUTPUT);
    e |= esp_io_expander_set_level(ex, IO_EXPANDER_PIN_NUM_2, 1);
    e |= esp_io_expander_set_output_mode(ex, IO_EXPANDER_PIN_NUM_2, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    ESP_LOGI(TAG, "BENCH ext5v %s", esp_err_to_name(e));
    return e == ESP_OK;
}

// scan one pin order; returns number of devices found, fills list; reads the ST25R3916 id if 0x50 answers
static int scan(int sda, int scl, char *list, size_t n, int *nfc_id)
{
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t bc = { .i2c_port = -1, .sda_io_num = sda, .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true };
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) { snprintf(list, n, "bus init failed"); return -1; }
    int found = 0; list[0] = 0;
    for (int a = 0x08; a <= 0x77; a++) {
        if (i2c_master_probe(bus, a, 50) == ESP_OK) {
            size_t l = strlen(list);
            snprintf(list + l, n - l, "%s0x%02X", found ? " " : "", a);
            found++;
        }
    }
    *nfc_id = -1;
    if (strstr(list, "0x50")) {
        i2c_master_dev_handle_t dev;
        i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = NFC_ADDR, .scl_speed_hz = 100000 };
        if (i2c_master_bus_add_device(bus, &dc, &dev) == ESP_OK) {
            uint8_t cmd = 0x40 | 0x3F, v = 0;      // ST25R3916: mode 01 = register read, address 0x3F = IC identity
            if (i2c_master_transmit_receive(dev, &cmd, 1, &v, 1, 100) == ESP_OK) *nfc_id = v;
            i2c_master_bus_rm_device(dev);
        }
    }
    i2c_del_master_bus(bus);
    return found;
}

static void porta_task(void *arg)
{
    esp_log_level_set("i2c.master", ESP_LOG_NONE);   // empty addresses NACK; not errors
    bool p5 = ext5v_on();
    vTaskDelay(pdMS_TO_TICKS(300));
    for (;;) {
        char l1[96], l2[96]; int id1, id2;
        int n1 = scan(PORTA_A, PORTA_B, l1, sizeof l1, &id1);
        int n2 = scan(PORTA_B, PORTA_A, l2, sizeof l2, &id2);
        int id = id1 >= 0 ? id1 : id2;
        snprintf(s_porta_txt, sizeof s_porta_txt, "Port A (5V %s): SDA53/SCL54 [%s]  SDA54/SCL53 [%s]",
                 p5 ? "on" : "FAIL", n1 > 0 ? l1 : "none", n2 > 0 ? l2 : "none");
        if (id < 0) snprintf(s_nfc_txt, sizeof s_nfc_txt, "NFC: no ST25R3916 at 0x50");
        else snprintf(s_nfc_txt, sizeof s_nfc_txt, "NFC: ST25R3916 id 0x%02X (type %d rev %d) %s", id, id >> 3, id & 7,
                      (id >> 3) == 5 ? "OK" : "UNEXPECTED");
        ESP_LOGI(TAG, "BENCH porta a53b54=[%s] a54b53=[%s] nfc_id=%d", l1, l2, id);
        if (bsp_display_lock(100)) {
            lv_label_set_text(s_porta, s_porta_txt);
            lv_label_set_text(s_nfc, s_nfc_txt);
            bsp_display_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "BENCH registro bench start");
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer = true,
        .flags = { .buff_dma = false, .buff_spiram = true, .sw_rotate = true },
    };
    cfg.lvgl_port_cfg.task_stack = 12288;
    lv_display_t *disp = bsp_display_start_with_config(&cfg);
    if (!disp) { ESP_LOGE(TAG, "BENCH display init FAILED"); return; }
    bsp_display_rotate(disp, LV_DISPLAY_ROTATION_90);
    bsp_display_backlight_on();
    bsp_display_lock(0);
    build_ui();
    bsp_display_unlock();
    ESP_LOGI(TAG, "BENCH display ok %ldx%ld", (long)lv_display_get_horizontal_resolution(disp), (long)lv_display_get_vertical_resolution(disp));
    lv_indev_t *in = bsp_display_get_input_dev();
    bsp_display_lock(0);
    if (in) lv_indev_add_event_cb(in, on_indev, LV_EVENT_PRESSED, NULL);
    lv_timer_create(poll_cb, 20, NULL);
    bsp_display_unlock();
    char sb[200];
    xTaskCreate(porta_task, "porta", 4096, NULL, 4, NULL);
    for (int i = 0;; i++) {
        if (i % 6 == 0) {   // every 30 s: is the touch input there at all, and who is on the system I2C bus
            bsp_display_lock(0); sysbus_list(sb, sizeof sb); bsp_display_unlock();
            ESP_LOGI(TAG, "BENCH touchdiag indev=%s sysbus=[%s]", in ? "present" : "MISSING", sb);
        }
        ESP_LOGI(TAG, "BENCH touch obj=%lu indev=%lu poll=%lu", (unsigned long)s_presses,
                 (unsigned long)s_indev_press, (unsigned long)s_poll_pressed);
        ESP_LOGI(TAG, "BENCH status up=%llds presses=%lu heap_int=%u psram=%u", esp_timer_get_time() / 1000000,
                 (unsigned long)s_presses, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
