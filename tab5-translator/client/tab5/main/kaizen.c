// KaizenLab folder: Línea (live KPIs of kaizen-lab.io) and Controles (andon, ideas, lab actions, remotes).
// PAPP OS 0.5.1, lane "PAPP5 KaizenLab UI", 2026-12-12. Design: the artifact boards KaizenLab / Línea / Controles.
//
// Línea reads GET /lab/kpi from the PAPP server (server/papp/app.py), which fetches the two files the public page
// kaizen-lab.io/kpi/ itself loads and returns the nine numbers flat. Refreshed every 15 minutes; the last answer is
// kept in NVS ("labkpi") so the board still shows it, marked as such, when the server cannot be reached.
// Controles: Andon posts to the existing /line/event route. Ideas and PDCA cycles are spoken and go to the server's
// review queue (POST /lab/idea; nothing is published from here). Lab: "Despertar cachy" is called by the Tab5 itself,
// because the PAPP server sleeps with cachy; its address comes from GET /lab/actions and is kept in NVS ("labwake").
// "Dormir cachy" and "Liberar GPU" go through the server (POST /lab/action/<name>), which holds the trigger header.
#include "notes.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include <stdarg.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "ui_priv.h"
#include "papp.h"
#include "papp_http.h"
#include "remotes.h"
#include "audio.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"

static const char *TAG = "kaizen";
#define BODY_Y 175
#define BODY_H (662 - BODY_Y)

// ---------------------------------------------------------------- folder
static lv_obj_t *s_folder;
static void on_open_line(lv_event_t *e) { kpi_app_open(); }
static void on_open_ctl(lv_event_t *e) { controls_app_open(); }
static void big_tile(const char *icon, uint32_t col, const char *name, const char *sub, const char *const *pts, int x, lv_event_cb_t cb)
{
    lv_obj_t *t = lv_obj_create(s_folder);
    plain(t, C_PANEL);
    lv_obj_set_size(t, 612, BODY_H); lv_obj_set_pos(t, x, BODY_Y);
    lv_obj_set_style_radius(t, 26, 0);
    lv_obj_set_style_pad_all(t, 28, 0);
    lv_obj_set_style_pad_row(t, 8, 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(C_LINE), LV_STATE_PRESSED);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *ic = lv_obj_create(t); plain(ic, col);
    lv_obj_set_size(ic, 96, 96); lv_obj_set_style_radius(ic, 26, 0);
    lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *il = label(ic, &lv_font_montserrat_40, C_BG, icon); lv_obj_center(il);
    lv_obj_t *gap = lv_obj_create(t); lv_obj_remove_style_all(gap); lv_obj_set_size(gap, 10, 14);
    label(t, f40, C_TEXT, name);
    label(t, f24, C_DIM, sub);
    lv_obj_t *g2 = lv_obj_create(t); lv_obj_remove_style_all(g2); lv_obj_set_flex_grow(g2, 1);
    for (int i = 0; pts[i]; i++) {
        char b[96]; snprintf(b, sizeof b, "·  %s", pts[i]);
        label(t, f24, 0xC4CED8, b);
    }
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);
}
void kaizen_folder_open(void)
{
    if (!s_folder) {
        ui_brand_frame(&s_folder, "KaizenLab", NULL);
        static const char *const A[] = { "Uptime and backups", "AI renders, PDCA, ideas", "3D printing: RFT, COPQ, make vs buy", NULL };
        static const char *const B[] = { "Andon calls", "Idea and PDCA capture", "Lab actions", "Dial and StickS3", NULL };
        big_tile(LV_SYMBOL_CHARGE, C_AMBER, "Línea", "Live KPIs from kaizen-lab.io", A, 20, on_open_line);
        big_tile(LV_SYMBOL_REFRESH, C_BLUE, "Controles", "Andon, ideas, lab and remotes", B, 648, on_open_ctl);
    }
    open_scr(s_folder);
}
static void on_back_folder(lv_event_t *e) { kaizen_folder_open(); }

// ---------------------------------------------------------------- Línea: nine KPI cards
typedef struct { const char *key, *name, *unit, *note; int dec; } kpi_t;
static const kpi_t KPI[9] = {
    { "uptime_pct",         "Uptime",                 "%",           "30 días, servicios base",  2 },
    { "backup_streak_days", "Backup streak",          "días",        "Noches seguidas en verde", 0 },
    { "renders_per_day",    "AI renders",             "por día",     "Últimos 7 días",           1 },
    { "pdca_total",         "PDCA cycles",            "total",       "Ciclos registrados",       0 },
    { "ideas_per_month",    "Ideas",                  "por mes",     "Promedio desde jul 2026",  1 },
    { "fixes_3d",           "3D-printed fixes",       "total",       "Resuelto imprimiendo",     0 },
    { "make_h",             "Make vs buy",            "h",           "Mediana, pedido a pieza",  1 },
    { "rft_pct",            "RFT · Right First Time", "%",           "Piezas bien a la primera", 0 },
    { "copq_mxn",           "COPQ",                   "MXN por mes", "Costo de mala calidad",    2 },
};
static lv_obj_t *s_kpi, *k_val[9], *k_src, *k_when;
static TaskHandle_t s_ktask;
static volatile bool s_kick;
static char *s_snap;                  // last good JSON (heap)
static bool s_snap_live;              // false = from NVS or an earlier fetch that could not be repeated

static double jnum(const char *j, const char *k)
{
    char pat[40]; snprintf(pat, sizeof pat, "\"%s\":", k);
    const char *p = j ? strstr(j, pat) : NULL;
    if (!p) return NAN;
    p += strlen(pat);
    while (*p == ' ') p++;
    if (*p != '-' && (*p < '0' || *p > '9')) return NAN;      // null, or a string
    return strtod(p, NULL);
}
static time_t utc_iso(const char *s)                          // "2026-12-13T02:30:32Z" -> epoch (no timegm in newlib)
{
    int y, mo, d, h, mi, se;
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    y -= mo <= 2;
    long era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (time_t)((era * 146097 + (long)doe - 719468) * 86400L + h * 3600 + mi * 60 + se);
}
static void kpi_show(void)                                    // display lock held
{
    if (!s_kpi) return;
    for (int i = 0; i < 9; i++) {
        double v = jnum(s_snap, KPI[i].key);
        char b[32];
        if (isnan(v)) snprintf(b, sizeof b, "––"); else snprintf(b, sizeof b, "%.*f", KPI[i].dec, v);
        lv_label_set_text(k_val[i], b);
    }
    char when[96] = "Cada 15 min · sin lectura todavía";
    char *u = s_snap ? json_str(s_snap, "updated_at") : NULL;
    time_t t = utc_iso(u);
    free(u);
    if (t) { struct tm tm; localtime_r(&t, &tm); snprintf(when, sizeof when, "Cada 15 min · última lectura %02d:%02d", tm.tm_hour, tm.tm_min); }
    lv_label_set_text(k_when, when);
    bool stale_srv = s_snap && strstr(s_snap, "\"stale\":true");
    if (s_snap && s_snap_live && !stale_srv) {
        lv_label_set_text(k_src, LV_SYMBOL_OK " En vivo · kaizen-lab.io");
        lv_obj_set_style_text_color(k_src, lv_color_hex(0x4ADE80), 0);
    } else {
        lv_label_set_text(k_src, s_snap ? LV_SYMBOL_WARNING " Sin conexión · lectura guardada" : LV_SYMBOL_WARNING " Sin conexión · sin datos");
        lv_obj_set_style_text_color(k_src, lv_color_hex(C_AMBER), 0);
    }
}
static void snap_store(const char *j)
{
    nvs_handle_t h;
    if (nvs_open("papp", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "labkpi", j); nvs_commit(h); nvs_close(h);
}
static void snap_load(void)
{
    nvs_handle_t h; size_t n = 0;
    if (nvs_open("papp", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_str(h, "labkpi", NULL, &n) == ESP_OK && n > 2 && n < 2048) {
        char *b = malloc(n);
        if (b && nvs_get_str(h, "labkpi", b, &n) == ESP_OK) { s_snap = b; s_snap_live = false; } else free(b);
    }
    nvs_close(h);
}
static void kpi_task(void *x)
{
    for (;;) {
        uint8_t *body = NULL; size_t len = 0;
        int st = papp_get("/lab/kpi", &body, &len);
        bool ok = st == 200 && body && strstr((char *)body, "\"uptime_pct\"");
        ESP_LOGI(TAG, "lab kpi HTTP %d (%u B)%s", st, (unsigned)len, ok ? "" : " - keeping the last reading");
        if (ok) {
            char *old_u = s_snap ? json_str(s_snap, "updated_at") : NULL, *new_u = json_str((char *)body, "updated_at");
            bool changed = !old_u || !new_u || strcmp(old_u, new_u);
            free(old_u); free(new_u);
            lock(); free(s_snap); s_snap = (char *)body; s_snap_live = true; kpi_show(); unlock();
            if (changed) snap_store(s_snap);
            ESP_LOGI(TAG, "lab kpi %s", s_snap);
        } else {
            free(body);
            lock(); s_snap_live = false; kpi_show(); unlock();
        }
        s_kick = false;
        for (int i = 0; i < 15 * 60 && !(s_kick && (!ok || i > 60)); i++) vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
void kpi_app_open(void)
{
    if (!s_kpi) {
        lv_obj_t *row = ui_brand_frame(&s_kpi, "Línea", on_back_folder);
        k_src = ui_chip(row, "…");
        k_when = ui_chip(row, "Cada 15 min");
        lv_obj_set_style_text_color(k_when, lv_color_hex(0xC4CED8), 0);
        const int w = (1240 - 2 * 14) / 3, h = (BODY_H - 2 * 14) / 3;
        for (int i = 0; i < 9; i++) {
            lv_obj_t *c = lv_obj_create(s_kpi);
            plain(c, C_PANEL);
            lv_obj_set_size(c, w, h); lv_obj_set_pos(c, 20 + (i % 3) * (w + 14), BODY_Y + (i / 3) * (h + 14));
            lv_obj_set_style_radius(c, 20, 0);
            lv_obj_set_style_pad_hor(c, 20, 0); lv_obj_set_style_pad_ver(c, 12, 0);
            lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t *n = label(c, f24, 0xC4CED8, KPI[i].name); lv_obj_align(n, LV_ALIGN_TOP_LEFT, 0, 0);
            lv_obj_t *vr = lv_obj_create(c); lv_obj_remove_style_all(vr);
            lv_obj_set_size(vr, LV_PCT(100), 50); lv_obj_align(vr, LV_ALIGN_LEFT_MID, 0, 4);
            lv_obj_set_flex_flow(vr, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(vr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
            lv_obj_set_style_pad_column(vr, 10, 0);
            lv_obj_remove_flag(vr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            k_val[i] = label(vr, f40, C_TEXT, "––");
            label(vr, f24, C_AMBER, KPI[i].unit);
            lv_obj_t *nt = label(c, f18, C_DIM, KPI[i].note); lv_obj_align(nt, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        }
        snap_load();
        kpi_show();
    }
    open_scr(s_kpi);
    s_kick = true;
    if (!s_ktask) xTaskCreatePinnedToCore(kpi_task, "labkpi", 6144, NULL, 3, &s_ktask, 0);
}

// ---------------------------------------------------------------- Controles
static lv_obj_t *s_ctl, *c_note, *c_andon[4], *r_state[2], *r_batt[2];
static bool s_call[4];
static const char *const ANDON[4] = { "Calidad", "Mantenimiento", "Material", "Paro" };
static const uint32_t ANDON_C[4] = { 0xFBBF24, 0x60A5FA, 0xC4B5FD, 0xEF4444 };
typedef struct { int i; bool call; } andon_req_t;

static void andon_paint(int i)
{
    lv_obj_set_style_bg_opa(c_andon[i], s_call[i] ? LV_OPA_COVER : LV_OPA_80, 0);
    lv_obj_set_style_border_width(c_andon[i], s_call[i] ? 4 : 0, 0);
    char b[48]; snprintf(b, sizeof b, s_call[i] ? LV_SYMBOL_BELL " %s" : "%s", ANDON[i]);
    lv_label_set_text(lv_obj_get_child(c_andon[i], 0), b);
}
static void andon_task(void *x)
{
    andon_req_t *q = x;
    char body[160];
    int n = snprintf(body, sizeof body, "{\"station\":\"papp5\",\"type\":\"%s\",\"reason\":\"%s\",\"text\":\"%s\"}",
                     q->call ? "andon" : "andon_clear", ANDON[q->i], ANDON[q->i]);
    papp_result_t r = {0};
    papp_post_bytes("/line/event", "application/json", (const uint8_t *)body, n, &r);
    ESP_LOGI(TAG, "andon %s %s -> HTTP %d", ANDON[q->i], q->call ? "call" : "clear", r.http_status);
    lock();
    char b[120];
    if (r.http_status == 200) {
        s_call[q->i] = q->call; andon_paint(q->i);
        snprintf(b, sizeof b, q->call ? LV_SYMBOL_OK " Andon %s enviado · toca otra vez para atender" : LV_SYMBOL_OK " Andon %s atendido", ANDON[q->i]);
    } else snprintf(b, sizeof b, LV_SYMBOL_WARNING " Andon %s no se envió (HTTP %d)", ANDON[q->i], r.http_status);
    lv_label_set_text(c_note, b);
    unlock();
    papp_result_free(&r);
    free(q);
    vTaskDelete(NULL);
}
static void on_andon(lv_event_t *e)
{
    andon_req_t *q = malloc(sizeof *q);
    if (!q) return;
    q->i = (int)(intptr_t)lv_event_get_user_data(e); q->call = !s_call[q->i];
    lv_label_set_text(c_note, "Enviando…");
    if (xTaskCreatePinnedToCore(andon_task, "andon", 6144, q, 3, NULL, 0) != pdPASS) free(q);
}

static void note(const char *t) { lock(); if (c_note) lv_label_set_text(c_note, t); unlock(); }   // any task
static void notef(const char *fmt, ...)
{
    char b[200]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    note(b);
}

// ---- Ideas y PDCA: tap, speak, tap -> POST /lab/idea?kind=... (WAV) -> the server's review queue ----
static const char *const IDEA_KIND[2] = { "idea", "pdca" };
static const char *const IDEA_NAME[2] = { "Idea", "Ciclo PDCA" };
static const char *const IDEA_BTN[2] = { LV_SYMBOL_PLUS "  Nueva idea", LV_SYMBOL_LOOP "  Ciclo PDCA" };
static lv_obj_t *c_idea[2], *c_idea_sub;
static volatile int s_rec_kind = -1;              // which button is recording, -1 = none
static int s_pending = -1;
typedef struct { int kind; uint8_t *wav; size_t len; char *text; } idea_req_t;

static void idea_task(void *x)
{
    idea_req_t *q = x;
    char path[64]; snprintf(path, sizeof path, "/lab/idea?kind=%s", IDEA_KIND[q->kind]);
    papp_result_t r = {0};
    if (q->wav) papp_post_bytes(path, "audio/wav", q->wav, q->len, &r);
    else papp_post_bytes(path, "application/json", (const uint8_t *)q->text, strlen(q->text), &r);
    const char *j = r.tgt_text;
    char *txt = j ? json_str(j, "text") : NULL;
    int id = j ? (int)jnum(j, "id") : 0;
    ESP_LOGI(TAG, "lab idea kind=%s -> HTTP %d id=%d pending=%d text='%.80s'", IDEA_KIND[q->kind], r.http_status, id,
             j ? (int)jnum(j, "pending") : -1, txt ? txt : "");
    if (r.http_status == 200 && id > 0) {
        s_pending = (int)jnum(j, "pending");
        notef(LV_SYMBOL_OK " %s #%d en revisión: «%.110s»", IDEA_NAME[q->kind], id, txt ? txt : "");
    } else if (r.http_status == 200) note(LV_SYMBOL_WARNING " No se entendió nada; no se guardó");
    else notef(LV_SYMBOL_WARNING " %s no se guardó (HTTP %d)", IDEA_NAME[q->kind], r.http_status);
    free(txt); papp_result_free(&r); free(q->wav); free(q->text); free(q);
    vTaskDelete(NULL);
}
static void idea_send(int kind, uint8_t *wav, size_t len, const char *text)
{
    idea_req_t *q = calloc(1, sizeof *q);
    if (q) { q->kind = kind; q->wav = wav; q->len = len; q->text = text ? strdup(text) : NULL; }
    if (!q || xTaskCreatePinnedToCore(idea_task, "labidea", 8192, q, 3, NULL, 0) != pdPASS) { free(wav); if (q) free(q->text); free(q); }
}
static void idea_wav(uint8_t *wav, size_t len, void *ud)          // recorder task; owns wav
{
    int kind = (int)(intptr_t)ud;
    s_rec_kind = -1;
    if (len < 44 + 16000) { free(wav); note("Muy corto; no se guardó"); return; }   // under half a second
    note("Transcribiendo…");
    idea_send(kind, wav, len, NULL);
}
static void on_idea(lv_event_t *e)
{
    int kind = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_rec_kind >= 0) { audio_note_stop(); return; }           // second tap (either button) ends the recording
    if (audio_recording()) { lv_label_set_text(c_note, "El micrófono está ocupado"); return; }
    if (audio_note_start(90, idea_wav, (void *)(intptr_t)kind)) {
        s_rec_kind = kind;
        lv_label_set_text(c_note, "Grabando… di tu idea y toca otra vez para terminar");
    } else lv_label_set_text(c_note, LV_SYMBOL_WARNING " No se pudo abrir el micrófono");
}

// ---- Lab ----
enum { L_WAKE, L_SLEEP, L_FREE };
static lv_obj_t *c_lab[3];
static bool s_lab_ok[3];                           // what the server says it can do (L_WAKE: an address is known)
static bool s_lab_busy;
static int64_t s_sleep_armed;                      // first tap on "Dormir cachy" (µs), second within 6 s confirms
static char s_wake_url[200];

static void wake_url_load(void)
{
    nvs_handle_t h; size_t n = sizeof s_wake_url;
    if (nvs_open("papp", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_str(h, "labwake", s_wake_url, &n) != ESP_OK) s_wake_url[0] = 0;
    nvs_close(h);
}
static void actions_task(void *x)                  // GET /lab/actions: capabilities, pending count, wake address
{
    uint8_t *body = NULL; size_t len = 0;
    int st = papp_get("/lab/actions", &body, &len);
    if (st == 200 && body) {
        const char *j = (const char *)body;
        s_lab_ok[L_SLEEP] = strstr(j, "\"sleep\":true") != NULL;
        s_lab_ok[L_FREE] = strstr(j, "\"free\":true") != NULL;
        s_pending = (int)jnum(j, "pending");
        char *u = json_str(j, "wake_url");
        if (u && !strncmp(u, "http", 4) && strlen(u) < sizeof s_wake_url && strcmp(u, s_wake_url)) {
            strcpy(s_wake_url, u);
            nvs_handle_t h;
            if (nvs_open("papp", NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, "labwake", u); nvs_commit(h); nvs_close(h); }
        }
        free(u);
    }
    s_lab_ok[L_WAKE] = s_wake_url[0] != 0;
    ESP_LOGI(TAG, "lab actions HTTP %d: wake address %s, sleep %d, free %d, pending %d", st, s_wake_url[0] ? "known" : "unknown",
             s_lab_ok[L_SLEEP], s_lab_ok[L_FREE], s_pending);
    free(body);
    vTaskDelete(NULL);
}
static void lab_task(void *x)
{
    int which = (int)(intptr_t)x & 0xff; bool dry = ((int)(intptr_t)x & 0x100) != 0;
    int st = -1; char out[160] = "";
    if (which == L_WAKE) {                         // straight to the lab's webhook: works while cachy and its server sleep
        char url[240]; snprintf(url, sizeof url, "%s%s", s_wake_url, dry ? (strchr(s_wake_url, '?') ? "&f=--dry-run" : "?f=--dry-run") : "");
        esp_http_client_config_t c = { .url = url, .timeout_ms = 60000, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048 };
        esp_http_client_handle_t h = esp_http_client_init(&c);
        if (h && esp_http_client_open(h, 0) == ESP_OK) {
            esp_http_client_fetch_headers(h);
            st = esp_http_client_get_status_code(h);
            int n = esp_http_client_read(h, out, sizeof out - 1); out[n > 0 ? n : 0] = 0;
        }
        if (h) esp_http_client_cleanup(h);
        ESP_LOGI(TAG, "lab wake%s -> HTTP %d %.120s", dry ? " (dry-run)" : "", st, out);
        if (st == 200) note(strstr(out, "already up") ? LV_SYMBOL_OK " cachy ya está despierta" : LV_SYMBOL_OK " Despertar cachy: enviado, tarda cerca de un minuto");
        else notef(LV_SYMBOL_WARNING " Despertar cachy no salió (HTTP %d)", st);
    } else {
        char path[64]; snprintf(path, sizeof path, "/lab/action/%s%s", which == L_SLEEP ? "sleep-cachy" : "free-gpu", dry ? "?dry=1" : "");
        papp_result_t r = {0};
        papp_post_bytes(path, "application/json", (const uint8_t *)"{}", 2, &r);
        st = r.http_status;
        bool ok = st == 200 && r.tgt_text && strstr(r.tgt_text, "\"ok\":true");
        ESP_LOGI(TAG, "lab %s%s -> HTTP %d %.120s", path, "", st, r.tgt_text ? r.tgt_text : "");
        const char *nm = which == L_SLEEP ? "Dormir cachy" : "Liberar GPU";
        if (st == 200 && r.tgt_text && strstr(r.tgt_text, "\"skipped\":true")) notef(LV_SYMBOL_WARNING " %s: cachy está ocupada y no se durmió", nm);
        else if (ok) notef(LV_SYMBOL_OK " %s: enviado%s", nm, which == L_SLEEP ? " · despierta a las 06:00" : "");
        else if (st == 503) notef(LV_SYMBOL_WARNING " %s: el servidor no tiene el encabezado de disparo", nm);
        else if (st < 0 && which == L_SLEEP) notef("%s: sin respuesta del servidor (¿ya duerme?)", nm);
        else notef(LV_SYMBOL_WARNING " %s no salió (HTTP %d)", nm, st);
        papp_result_free(&r);
    }
    s_lab_busy = false;
    vTaskDelete(NULL);
}
static void lab_run(int which, bool dry)
{
    if (s_lab_busy) return;
    s_lab_busy = true;
    if (xTaskCreatePinnedToCore(lab_task, "labact", 8192, (void *)(intptr_t)(which | (dry ? 0x100 : 0)), 3, NULL, 0) != pdPASS) s_lab_busy = false;
}
static void on_lab(lv_event_t *e)
{
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_lab_busy) return;
    if (which == L_WAKE && !s_wake_url[0]) { lv_label_set_text(c_note, "Despertar cachy: falta la dirección; abre Controles una vez con el servidor en línea"); return; }
    if (which == L_SLEEP) {
        int64_t now = esp_timer_get_time();
        if (now - s_sleep_armed > 6000000) { s_sleep_armed = now; lv_label_set_text(c_note, "Dormir cachy: toca otra vez para confirmar"); return; }
        s_sleep_armed = 0;
    }
    lv_label_set_text(c_note, which == L_WAKE ? "Despertando cachy…" : "Enviando…");
    lab_run(which, false);
}

// Console (main.c): lab wake [dry] | lab sleep dry | lab free dry | lab idea <text> | lab pdca <text> | lab actions
// "sleep" and "free" only run as dry-runs from the console; the real ones need the two taps on the screen.
void kaizen_console(const char *a)
{
    while (*a == ' ') a++;
    bool dry = strstr(a, " dry") != NULL;
    if (!strncmp(a, "wake", 4)) { wake_url_load(); if (s_wake_url[0]) lab_run(L_WAKE, dry); else ESP_LOGW(TAG, "lab wake: no address in NVS yet"); }
    else if (!strncmp(a, "sleep", 5)) lab_run(L_SLEEP, true);
    else if (!strncmp(a, "free", 4)) lab_run(L_FREE, true);
    else if (!strncmp(a, "actions", 7)) { wake_url_load(); xTaskCreatePinnedToCore(actions_task, "labcfg", 6144, NULL, 3, NULL, 0); }
    else if (!strncmp(a, "idea ", 5) || !strncmp(a, "pdca ", 5)) {
        char esc[300], body[340]; int k = 0;
        for (const char *p = a + 5; *p && k < (int)sizeof esc - 2; p++) { if (*p == '"' || *p == '\\') esc[k++] = '\\'; esc[k++] = *p; }
        esc[k] = 0;
        snprintf(body, sizeof body, "{\"text\":\"%s\"}", esc);
        idea_send(a[0] == 'p', NULL, 0, body);
    }
    else ESP_LOGW(TAG, "lab: wake [dry] | sleep dry | free dry | idea <text> | pdca <text> | actions");
}

static lv_obj_t *panel(int col, int rowi, const char *title, const char *sub)
{
    const int w = (1240 - 16) / 2, h = (BODY_H - 16) / 2;
    lv_obj_t *p = lv_obj_create(s_ctl);
    plain(p, C_PANEL);
    lv_obj_set_size(p, w, h); lv_obj_set_pos(p, 20 + col * (w + 16), BODY_Y + rowi * (h + 16));
    lv_obj_set_style_radius(p, 22, 0);
    lv_obj_set_style_pad_all(p, 18, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = label(p, f24, C_TEXT, title); lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t *s = label(p, f18, C_DIM, sub); lv_obj_align_to(s, t, LV_ALIGN_OUT_RIGHT_BOTTOM, 12, 0);
    return p;                                             // content area: y 44.., 576 x ~156
}
static lv_obj_t *btn(lv_obj_t *p, const char *txt, uint32_t bg, uint32_t fg, int x, int y, int w, int h)
{
    lv_obj_t *b = lv_obj_create(p);
    plain(b, bg);
    lv_obj_set_size(b, w, h); lv_obj_set_pos(b, x, y);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_opa(b, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = label(b, f24, fg, txt); lv_obj_center(l);
    return b;
}
static void ctl_tick(lv_timer_t *t)
{
    if (lv_screen_active() != s_ctl) return;
    for (int i = 0; i < 2; i++) {                 // the recording button turns red and counts
        bool rec = s_rec_kind == i;
        lv_obj_set_style_bg_color(c_idea[i], lv_color_hex(rec ? 0xEF4444 : 0x243041), 0);
        char b[48];
        if (rec) snprintf(b, sizeof b, LV_SYMBOL_STOP "  %d s · toca para terminar", (int)audio_rec_seconds()); else snprintf(b, sizeof b, "%s", IDEA_BTN[i]);
        lv_label_set_text(lv_obj_get_child(c_idea[i], 0), b);
        lv_obj_set_style_text_color(lv_obj_get_child(c_idea[i], 0), lv_color_hex(C_TEXT), 0);
    }
    if (s_pending >= 0) { char b[64]; snprintf(b, sizeof b, "A revisión antes de contar · %d en espera", s_pending); lv_label_set_text(c_idea_sub, b); }
    for (int i = 0; i < 3; i++) lv_obj_set_style_text_color(lv_obj_get_child(c_lab[i], 0), lv_color_hex(s_lab_ok[i] ? C_TEXT : C_DIM), 0);
    static const char *const KIND[2] = { "dial", "stick" };
    for (int i = 0; i < 2; i++) {
        bool on = false; int batt = -1, age = -1;
        bool known = remotes_status(KIND[i], &on, &batt, &age);
        char b[40];
        if (!known) snprintf(b, sizeof b, "sin enlazar");
        else if (on) snprintf(b, sizeof b, LV_SYMBOL_OK " en línea");
        else snprintf(b, sizeof b, "visto hace %d s", age);
        lv_label_set_text(r_state[i], b);
        lv_obj_set_style_text_color(r_state[i], lv_color_hex(known && on ? 0x4ADE80 : C_DIM), 0);
        if (batt >= 0) snprintf(b, sizeof b, LV_SYMBOL_BATTERY_FULL " %d%%", batt); else snprintf(b, sizeof b, LV_SYMBOL_BATTERY_EMPTY " —");
        lv_label_set_text(r_batt[i], b);
    }
}
void controls_app_open(void)
{
    if (!s_ctl) {
        lv_obj_t *row = ui_brand_frame(&s_ctl, "Controles", on_back_folder);
        c_note = label(row, f18, 0xC4CED8, "");
        lv_obj_set_width(c_note, 900);
        lv_label_set_long_mode(c_note, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(c_note, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_t *p = panel(0, 0, "Andon", "Llamar o atender");
        for (int i = 0; i < 4; i++) {
            c_andon[i] = btn(p, ANDON[i], ANDON_C[i], C_BG, (i % 2) * 294, 44 + (i / 2) * 82, 282, 72);
            lv_obj_add_event_cb(c_andon[i], on_andon, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            andon_paint(i);
        }
        p = panel(1, 0, "Ideas y PDCA", "A revisión antes de contar");
        c_idea_sub = lv_obj_get_child(p, 1);
        for (int i = 0; i < 2; i++) {
            c_idea[i] = btn(p, IDEA_BTN[i], 0x243041, C_TEXT, i * 294, 44, 282, 154);
            lv_obj_add_event_cb(c_idea[i], on_idea, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        p = panel(0, 1, "Lab", "Acciones de un toque");
        static const char *const LAB[3] = { LV_SYMBOL_POWER "\nDespertar\ncachy", LV_SYMBOL_EYE_CLOSE "\nDormir\ncachy", LV_SYMBOL_REFRESH "\nLiberar\nGPU" };
        for (int i = 0; i < 3; i++) {
            c_lab[i] = btn(p, LAB[i], 0x243041, C_DIM, i * 196, 44, 184, 154);
            lv_obj_set_style_text_align(lv_obj_get_child(c_lab[i], 0), LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_add_event_cb(c_lab[i], on_lab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        wake_url_load();
        s_lab_ok[L_WAKE] = s_wake_url[0] != 0;
        p = panel(1, 1, "Remotos", "Dial and StickS3");
        static const char *const RN[2] = { "Dial", "StickS3" };
        for (int i = 0; i < 2; i++) {
            lv_obj_t *r = lv_obj_create(p);
            plain(r, C_BG);
            lv_obj_set_size(r, 576, 72); lv_obj_set_pos(r, 0, 44 + i * 82);
            lv_obj_set_style_radius(r, 16, 0);
            lv_obj_set_style_pad_hor(r, 18, 0);
            lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t *n = label(r, f24, C_TEXT, RN[i]); lv_obj_align(n, LV_ALIGN_LEFT_MID, 0, 0);
            r_batt[i] = label(r, f18, C_DIM, ""); lv_obj_align(r_batt[i], LV_ALIGN_RIGHT_MID, 0, 0);
            r_state[i] = label(r, f18, C_DIM, ""); lv_obj_align(r_state[i], LV_ALIGN_RIGHT_MID, -110, 0);
        }
        lv_timer_create(ctl_tick, 1000, NULL);
    }
    open_scr(s_ctl);
    xTaskCreatePinnedToCore(actions_task, "labcfg", 6144, NULL, 3, NULL, 0);
    ctl_tick(NULL);
}
