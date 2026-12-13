// PAPP Tab5 UI — dark split screen (D1, Erick 2026-11-07): left PTT = ES/EN speaker (teal),
// right PTT = 中文 speaker (amber), conversation in the middle, status bar on top.
#include "ui.h"
#include "remotes.h"
#include "audio.h"
#include "papp_http.h"
#include "battery.h"
#include "settings.h"
#include "bsp/m5stack_tab5.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "brand.h"
#include "camera.h"
#include "ui_priv.h"

#define MAX_TURNS 24

extern const uint8_t cjk_start[] asm("_binary_papp_cjk_ttf_start");
extern const uint8_t cjk_end[]   asm("_binary_papp_cjk_ttf_end");

static lv_display_t *s_disp;
lv_font_t *f18, *f24, *f30, *f40, *f_logo;
static lv_obj_t *scr, *chat, *lbl_ep, *lbl_wifi, *lbl_batt, *btn_demo, *lbl_demo, *spin, *lbl_status;
static lv_obj_t *ptt[2], *ptt_hint[2], *ptt_bar[2];
static int64_t s_busy_t0;
static bool s_busy;
static char s_busy_msg[96];

static uint32_t side_color(int side) { return side ? C_AMBER : C_TEAL; }

// Glyph caches, sized on purpose. Every cached glyph holds about 0.2 kB of INTERNAL RAM (small bookkeeping blocks;
// the bitmap itself goes to PSRAM) and a cache never shrinks. Measured 2026-11-11 by typing 537 different Chinese
// characters into Escribe: free internal RAM 238 -> 135 kB, flat once the cache's 512 entries were full, and still
// 135 kB back on the home screen. Six sizes x 512 entries is more than the 296 kB that are free after boot, and
// internal RAM is what Wi-Fi and the USB host live on - a day of Chinese text would have used it up. A size now
// gets about as many entries as one screen shows at once; past that the least recently used glyph is rasterised
// again when it comes back (a few milliseconds).
static int glyph_cache_for(int px) { return px >= 90 ? 12 : px >= 60 ? 48 : px >= 28 ? 96 : px >= 24 ? 128 : 96; }

lv_font_t *mkfont(int px)
{
    lv_font_t *f = lv_tiny_ttf_create_data_ex(cjk_start, cjk_end - cjk_start, px, LV_FONT_KERNING_NORMAL, glyph_cache_for(px));
    if (!f) return (lv_font_t *)&lv_font_montserrat_24;
    f->fallback = px >= 36 ? &lv_font_montserrat_40 : px >= 26 ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
    return f;
}

lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, uint32_t col, const char *t)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, t);
    return l;
}

void plain(lv_obj_t *o, uint32_t bg)
{
    lv_obj_remove_style_all(o);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

// ---------- language chips and the single hold-to-talk button (0.5.1) ----------
// One button, one direction: the left chip is the language spoken, the right chip the language answered in.
// Tap the arrows to swap the direction, tap a chip for the next pair. ptt[0] == ptt[1], ptt_hint[] and ptt_bar[]
// point at the same widgets, so the remotes (which press "side 0" or "side 1") keep working unchanged.
static int s_dir;                         // 0 = left language of the pair speaks, 1 = the right one
static lv_obj_t *chip_lang[2], *cap_src, *cap_tgt, *lbl_src, *hint_ph;
static const char *lang_name(lang_t l) { static const char *n[] = { "Español", "English", "中文" }; return l < LANG_COUNT ? n[l] : "?"; }
static const char *lang_caps(lang_t l) { static const char *n[] = { "ESPAÑOL", "ENGLISH", "中文" }; return l < LANG_COUNT ? n[l] : "?"; }
#define PTT_HINT "Mantén presionado para hablar"
static void refresh_ptt_labels(void)
{
    lang_t l, r; pair_langs(papp_get_pair(), &l, &r);
    lang_t src = s_dir ? r : l, tgt = s_dir ? l : r;
    lv_label_set_text(chip_lang[0], lang_name(src));
    lv_label_set_text(chip_lang[1], lang_name(tgt));
    lv_label_set_text(cap_src, lang_caps(src));
    lv_label_set_text(cap_tgt, lang_caps(tgt));
    lv_label_set_text(ptt_hint[0], PTT_HINT);
}

static void on_pair(lv_event_t *e)        // a chip: next language pair
{
    if (audio_recording() || s_busy) return;
    papp_set_pair((pair_t)(((int)papp_get_pair() + 1) % PAIR_COUNT));
    refresh_ptt_labels();
}
static void on_swap(lv_event_t *e)        // the arrows: the other side speaks
{
    if (audio_recording() || s_busy) return;
    s_dir ^= 1;
    refresh_ptt_labels();
}

// ---------- push-to-talk ----------
static int s_rside;                       // side of the last PTT (remotes ack state)
static void ptt_set(int side, bool down)
{
    if (down) {
        if (s_busy || papp_demo_running()) { ui_set_hint("Espera un momento"); return; }
        s_rside = side;
        if (side != s_dir) { s_dir = side; refresh_ptt_labels(); }     // a remote chose the other side
        audio_rec_start(side);
        lv_obj_set_style_bg_color(ptt[0], lv_color_hex(C_AMBER), 0);
    } else {
        audio_rec_stop();
        lv_obj_set_style_bg_color(ptt[0], lv_color_hex(C_TEAL), 0);
        lv_bar_set_value(ptt_bar[0], 0, LV_ANIM_OFF);
        refresh_ptt_labels();
    }
}
static void on_ptt(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) ptt_set(s_dir, true);
    else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) ptt_set(s_dir, false);
}
static void on_open_type(lv_event_t *e) { home_open_type(); }
static void on_open_cam(lv_event_t *e) { if (!audio_recording() && !s_busy) cam_app_open(); }

// ---------- bubbles ----------
typedef struct { int16_t *pcm; size_t n; int rate; papp_job_t *retry; } bubble_t;
static bubble_t *s_last;                  // newest playable bubble (remote 'replay')

static void on_bubble_del(lv_event_t *e)
{
    bubble_t *b = lv_event_get_user_data(e);
    if (!b) return;
    if (s_last == b) s_last = NULL;
    free(b->pcm);
    if (b->retry) { if (b->retry->wav_owned) free(b->retry->wav); free(b->retry); }
    free(b);
}

static void on_bubble_tap(lv_event_t *e);
static void on_retry(lv_event_t *e);

static lv_obj_t *mk_bubble(int side, uint32_t border)
{
    if (hint_ph) { lv_obj_delete(hint_ph); hint_ph = NULL; }           // the "translation appears here" line
    while (lv_obj_get_child_count(chat) >= MAX_TURNS) lv_obj_delete(lv_obj_get_child(chat, 0));
    lv_obj_t *b = lv_obj_create(chat);
    plain(b, C_PANEL);
    lv_obj_set_width(b, LV_PCT(94));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_pad_all(b, 16, 0);
    lv_obj_set_style_pad_row(b, 6, 0);
    lv_obj_set_style_border_side(b, side ? LV_BORDER_SIDE_RIGHT : LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(b, 6, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(border), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, side ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, side ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    return b;
}

static lv_obj_t *wrap_label(lv_obj_t *p, const lv_font_t *f, uint32_t col, const char *t, int side)
{
    lv_obj_t *l = label(p, f, col, t && *t ? t : "—");
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, side ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    return l;
}

void ui_add_turn(const papp_job_t *job, papp_result_t *r, bool offline)
{
    lock();
    lv_obj_t *b = mk_bubble(job->side, side_color(job->side));
    char hdr[160];
    snprintf(hdr, sizeof hdr, "%s → %s", lang_label(job->src), lang_label(job->tgt));
    wrap_label(b, f18, C_DIM, hdr, job->side);
    wrap_label(b, f24, C_DIM, r->src_text, job->side);
    lv_label_set_text(lbl_src, r->src_text && *r->src_text ? r->src_text : "—");
    lv_obj_set_style_text_color(lbl_src, lv_color_hex(C_TEXT), 0);
    wrap_label(b, f40, C_TEXT, r->tgt_text, job->side);
    char meta[200];
    if (offline) snprintf(meta, sizeof meta, LV_SYMBOL_PLAY "  demo · sin conexión / offline");
    else snprintf(meta, sizeof meta, LV_SYMBOL_PLAY "  %.1f s  ·  ASR %.1f · MT %.1f · TTS %.1f  ·  %s",
                  r->rtt_ms / 1000.f, r->t_asr / 1000.f, r->t_nmt / 1000.f, r->t_tts / 1000.f,
                  papp_endpoint_name(r->endpoint));
    wrap_label(b, f18, side_color(job->side), meta, job->side);
    bubble_t *bd = calloc(1, sizeof *bd);
    bd->pcm = r->pcm; bd->n = r->samples; bd->rate = r->rate;
    r->pcm = NULL;                        // ownership moved to the bubble
    if (bd->pcm) s_last = bd;
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_bubble_tap, LV_EVENT_CLICKED, bd);
    lv_obj_add_event_cb(b, on_bubble_del, LV_EVENT_DELETE, bd);
    lv_obj_scroll_to_view(b, LV_ANIM_ON);
    unlock();
}

void ui_add_error(papp_job_t *job, const papp_result_t *r)
{
    lock();
    lv_obj_t *b = mk_bubble(job->side, C_RED);
    const char *msg;
    char tmp[120];
    switch (r->http_status) {
    case 401: msg = papp_have_token() ? "Token rechazado (401) · 令牌无效" : "Sin token — provisionar por USB · 未配置令牌"; break;
    case 400: msg = "Audio o idioma no válido (400) · 音频无效"; break;
    case 413: msg = "Demasiado largo (> 30 s) · 太长了"; break;
    case 422: msg = "No se entendió — habla más cerca · 没听清，请靠近再说"; break;
    case 502: msg = "Servicio no disponible (502) · 服务不可用"; break;
    case -1:  msg = "Sin conexión al servidor · 无法连接服务器"; break;
    default:  snprintf(tmp, sizeof tmp, "Error HTTP %d · 出错了", r->http_status); msg = tmp;
    }
    wrap_label(b, f24, C_RED, msg, job->side);
    bubble_t *bd = calloc(1, sizeof *bd);
    bd->retry = job;
    if (r->http_status != 401 && r->http_status != 400 && r->http_status != 413 && r->http_status != 422) {
        lv_obj_t *btn = lv_button_create(b);
        lv_obj_set_style_bg_color(btn, lv_color_hex(C_LINE), 0);
        lv_obj_set_style_radius(btn, 14, 0);
        lv_obj_t *l = label(btn, f24, C_TEXT, LV_SYMBOL_REFRESH "  Reintentar · 重试");
        lv_obj_center(l);
        lv_obj_add_event_cb(btn, on_retry, LV_EVENT_CLICKED, bd);
    }
    lv_obj_add_event_cb(b, on_bubble_del, LV_EVENT_DELETE, bd);
    lv_obj_scroll_to_view(b, LV_ANIM_ON);
    unlock();
}

void papp_replay(int16_t *pcm, size_t n, int rate);   // main.c
static void on_bubble_tap(lv_event_t *e)
{
    bubble_t *b = lv_event_get_user_data(e);
    if (b && b->pcm && !s_busy && !audio_recording()) papp_replay(b->pcm, b->n, b->rate);
}

static void on_retry(lv_event_t *e)
{
    bubble_t *b = lv_event_get_user_data(e);
    if (!b || !b->retry || s_busy) return;
    papp_job_t *j = b->retry;
    // give the job a fresh copy of the audio: the bubble keeps its own until it is deleted
    papp_job_t *n = malloc(sizeof *n); *n = *j;
    if (j->wav_owned) { n->wav = malloc(j->wav_len); memcpy(n->wav, j->wav, j->wav_len); }
    if (!papp_submit(n)) { if (n->wav_owned) free(n->wav); free(n); }
}

// ---------- status ----------
void ui_busy(const papp_job_t *job, const char *msg)
{
    lock();
    s_busy = job != NULL;
    s_busy_t0 = esp_timer_get_time();
    snprintf(s_busy_msg, sizeof s_busy_msg, "%s", msg ? msg : "");
    if (s_busy) lv_obj_remove_flag(spin, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(spin, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lbl_status, s_busy ? s_busy_msg : "");
    unlock();
}

void ui_set_hint(const char *msg)
{
    lock();
    lv_label_set_text(lbl_status, msg);
    unlock();
}

void ui_demo_state(bool running, int idx, int count)
{
    lock();
    char t[32];
    if (running) snprintf(t, sizeof t, LV_SYMBOL_STOP " DEMO %d/%d", idx + 1, count);
    else snprintf(t, sizeof t, LV_SYMBOL_PLAY " DEMO");
    lv_label_set_text(lbl_demo, t);
    lv_obj_set_style_bg_color(btn_demo, lv_color_hex(running ? C_AMBER : C_PANEL), 0);
    lv_obj_set_style_text_color(lbl_demo, lv_color_hex(running ? C_BG : C_TEXT), 0);
    unlock();
}

volatile int64_t g_ui_beat_us;             // heartbeat for the UI watchdog in main.c
static void tick(lv_timer_t *t)
{
    static int n;
    g_ui_beat_us = esp_timer_get_time();
    for (int s = 0; s < 2; s++) lv_bar_set_value(ptt_bar[s], 0, LV_ANIM_OFF);
    if (audio_recording()) {
        char b[48]; int side = -1;
        if (lv_obj_has_state(ptt[0], LV_STATE_PRESSED)) side = s_dir;
        if (side < 0) side = s_rside & 1;      // push-to-talk from a remote (StickS3 / Dial): no finger on the screen
        if (side >= 0) {
            lv_bar_set_value(ptt_bar[side], audio_level(), LV_ANIM_OFF);
            snprintf(b, sizeof b, LV_SYMBOL_STOP "  %.1f s", audio_rec_seconds());
            lv_label_set_text(ptt_hint[side], b);
        }
    }
    if (s_busy) {
        char b[160]; float el = (esp_timer_get_time() - s_busy_t0) / 1e6f;
        snprintf(b, sizeof b, "%s  %.1f s%s", s_busy_msg, el,
                 el > 6 ? "  ·  primer uso: el servidor despierta (~10 s)" : "");
        lv_label_set_text(lbl_status, b);
    }
    if (++n % 10) return;           // status bar every ~1 s
    char b[96];
    if (!g_status.have_token) snprintf(b, sizeof b, LV_SYMBOL_WARNING " sin token");
    else if (g_status.endpoint < 0) snprintf(b, sizeof b, LV_SYMBOL_CLOSE " offline");
    else snprintf(b, sizeof b, LV_SYMBOL_OK " %s · %d ms", papp_endpoint_name(g_status.endpoint), g_status.health_ms);
    lv_label_set_text(lbl_ep, b);
    lv_obj_set_style_text_color(lbl_ep, lv_color_hex(g_status.endpoint < 0 || !g_status.have_token ? C_RED : C_GREEN), 0);
    if (g_status.wifi_up) snprintf(b, sizeof b, LV_SYMBOL_WIFI " %s %d", g_status.ssid, g_status.rssi);
    else snprintf(b, sizeof b, LV_SYMBOL_WIFI " —");
    lv_label_set_text(lbl_wifi, b);
    lv_obj_set_style_text_color(lbl_wifi, lv_color_hex(g_status.wifi_up ? C_TEXT : C_RED), 0);
    int pct = battery_percent(g_status.batt_v);
    if (pct < 0) snprintf(b, sizeof b, LV_SYMBOL_USB);
    else snprintf(b, sizeof b, "%s %d%%%s", pct > 75 ? LV_SYMBOL_BATTERY_FULL : pct > 50 ? LV_SYMBOL_BATTERY_3 :
                  pct > 25 ? LV_SYMBOL_BATTERY_2 : pct > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY,
                  pct, g_status.batt_a > 0.05f ? " " LV_SYMBOL_CHARGE : "");
    lv_label_set_text(lbl_batt, b);
}

static void on_demo(lv_event_t *e)
{
    papp_demo_toggle(lv_event_get_code(e) == LV_EVENT_LONG_PRESSED);
}

static void on_logo_home(lv_event_t *e) { home_show(); }
lv_obj_t *ui_translator_screen(void) { return scr; }
lv_display_t *ui_display(void) { return s_disp; }

void on_logo_long(lv_event_t *e)
{
    // flip the screen 180° for the other hand / USB side; remembered in NVS
    lv_display_rotation_t r = lv_display_get_rotation(s_disp) == LV_DISPLAY_ROTATION_90 ? LV_DISPLAY_ROTATION_270 : LV_DISPLAY_ROTATION_90;
    bsp_display_rotate(s_disp, r);
    settings_set_u8("rot", (uint8_t)r);
}

// ---------- splash ----------
static void splash_done(lv_timer_t *t)
{
    lv_obj_t *sp = lv_timer_get_user_data(t);
    lv_screen_load_anim(home_screen(), LV_SCREEN_LOAD_ANIM_FADE_IN, 400, 0, true);
    (void)sp;
    lv_timer_delete(t);
}

static void splash(void)
{
    lv_obj_t *sp = lv_obj_create(NULL);
    plain(sp, C_BG);
    // 0.5.0: the Zenilify Consulting logo carries the splash
    lv_obj_t *box = lv_obj_create(sp);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, 170);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, -120);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(box, 30, 0);
    lv_obj_t *bm = lv_image_create(box); lv_image_set_src(bm, &brand_mark_big);
    lv_obj_t *bw = lv_image_create(box); lv_image_set_src(bw, &brand_wordmark_big);
    lv_obj_t *t = label(sp, f40, C_TEXT, "PAPP OS");
    lv_obj_align(t, LV_ALIGN_CENTER, 0, 50);
    lv_obj_set_style_text_letter_space(t, 12, 0);
    lv_obj_t *s = label(sp, f30, C_DIM, "hardware y software integrados");
    lv_obj_align(s, LV_ALIGN_CENTER, 0, 120);
    lv_obj_t *v = label(sp, f18, C_DIM, "v" PAPP_VERSION "  ·  M5Stack Tab5  ·  ESP32-P4 + ESP32-C6");
    lv_obj_align(v, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_screen_load(sp);
    lv_timer_create(splash_done, 2200, sp);
}

// ---------- build ----------
void ui_init(lv_display_t *disp)
{
    s_disp = disp;
    lock();
    f18 = mkfont(20); f24 = mkfont(26); f30 = mkfont(30); f40 = mkfont(40); f_logo = mkfont(96);

    scr = lv_obj_create(NULL);
    plain(scr, C_BG);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui_brand_bar(scr);
    ui_brand_footer(scr);

    // Status labels and the DEMO button of the old top bar: still updated by tick(), no longer shown (the brand bar
    // carries Wi-Fi, server and battery). DEMO stays reachable from the console (`demo`).
    lv_obj_t *old = lv_obj_create(scr); lv_obj_remove_style_all(old); lv_obj_add_flag(old, LV_OBJ_FLAG_HIDDEN);
    lbl_ep = label(old, f18, C_DIM, "…");
    lbl_wifi = label(old, f18, C_DIM, LV_SYMBOL_WIFI);
    lbl_batt = label(old, f18, C_TEXT, "");
    btn_demo = lv_obj_create(old);
    lbl_demo = label(btn_demo, f18, C_TEXT, LV_SYMBOL_PLAY " DEMO");
    (void)on_demo; (void)on_logo_home; (void)side_color;

    // --- left card: title, language chips, what was said, the translations ---
    lv_obj_t *lc = lv_obj_create(scr);
    plain(lc, C_PANEL);
    lv_obj_set_size(lc, 800, 475); lv_obj_set_pos(lc, 20, 107);
    lv_obj_set_style_radius(lc, 26, 0);
    lv_obj_set_style_pad_all(lc, 24, 0);
    lv_obj_remove_flag(lc, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *hr = lv_obj_create(lc); lv_obj_remove_style_all(hr);
    lv_obj_set_size(hr, 752, 52); lv_obj_set_pos(hr, 0, 0);
    lv_obj_set_flex_flow(hr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hr, 14, 0);
    lv_obj_remove_flag(hr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *bk = ui_back_btn(hr, NULL);
    lv_obj_set_style_bg_color(bk, lv_color_hex(C_LINE), 0);
    label(hr, f40, C_TEXT, "Traductor");
    lv_obj_t *sp = lv_obj_create(hr); lv_obj_remove_style_all(sp); lv_obj_set_flex_grow(sp, 1);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *c = lv_obj_create(hr);
        plain(c, C_LINE);
        lv_obj_set_size(c, LV_SIZE_CONTENT, 48);
        lv_obj_set_style_pad_hor(c, 18, 0);
        lv_obj_set_style_radius(c, 24, 0);
        lv_obj_set_style_opa(c, LV_OPA_70, LV_STATE_PRESSED);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        chip_lang[i] = label(c, f24, C_TEXT, "");
        lv_obj_center(chip_lang[i]);
        lv_obj_add_event_cb(c, on_pair, LV_EVENT_CLICKED, NULL);
        if (i == 0) {
            lv_obj_t *sw = lv_obj_create(hr); lv_obj_remove_style_all(sw);
            lv_obj_set_size(sw, 56, 48);
            lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t *sl = label(sw, &lv_font_montserrat_20, C_DIM, LV_SYMBOL_LEFT LV_SYMBOL_RIGHT); lv_obj_center(sl);
            lv_obj_add_event_cb(sw, on_swap, LV_EVENT_CLICKED, NULL);
        }
    }
    lv_obj_t *sb = lv_obj_create(lc);                       // what was said
    plain(sb, C_BG);
    lv_obj_set_size(sb, 752, 92); lv_obj_set_pos(sb, 0, 68);
    lv_obj_set_style_radius(sb, 18, 0);
    lv_obj_set_style_pad_hor(sb, 20, 0); lv_obj_set_style_pad_ver(sb, 12, 0);
    lv_obj_remove_flag(sb, LV_OBJ_FLAG_SCROLLABLE);
    cap_src = label(sb, f18, C_DIM, ""); lv_obj_align(cap_src, LV_ALIGN_TOP_LEFT, 0, 0);
    lbl_src = label(sb, f24, C_DIM, "Lo que digas aparecerá aquí");
    lv_obj_set_width(lbl_src, 712); lv_label_set_long_mode(lbl_src, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl_src, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *tb = lv_obj_create(lc);                       // the translations (newest at the bottom, tap to hear again)
    plain(tb, C_BG);
    lv_obj_set_size(tb, 752, 251); lv_obj_set_pos(tb, 0, 176);
    lv_obj_set_style_radius(tb, 18, 0);
    lv_obj_set_style_border_width(tb, 1, 0); lv_obj_set_style_border_color(tb, lv_color_hex(C_TEAL), 0);
    lv_obj_set_style_pad_hor(tb, 20, 0); lv_obj_set_style_pad_ver(tb, 12, 0);
    lv_obj_remove_flag(tb, LV_OBJ_FLAG_SCROLLABLE);
    cap_tgt = label(tb, f18, C_TEAL, ""); lv_obj_align(cap_tgt, LV_ALIGN_TOP_LEFT, 0, 0);
    chat = lv_obj_create(tb);
    lv_obj_remove_style_all(chat);
    lv_obj_set_size(chat, 712, 195); lv_obj_set_pos(chat, 0, 30);
    lv_obj_set_flex_flow(chat, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(chat, 10, 0);
    lv_obj_set_scroll_dir(chat, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(chat, LV_SCROLLBAR_MODE_AUTO);
    hint_ph = label(chat, f40, C_DIM, "La traducción aparecerá aquí");

    // --- right card: the button ---
    lv_obj_t *rc = lv_obj_create(scr);
    plain(rc, C_PANEL);
    lv_obj_set_size(rc, 420, 475); lv_obj_set_pos(rc, 840, 107);
    lv_obj_set_style_radius(rc, 26, 0);
    lv_obj_remove_flag(rc, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *pb = lv_obj_create(rc);
    plain(pb, C_TEAL);
    lv_obj_set_size(pb, 248, 248); lv_obj_align(pb, LV_ALIGN_TOP_MID, 0, 44);
    lv_obj_set_style_radius(pb, 124, 0);
    lv_obj_add_flag(pb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(pb, LV_OBJ_FLAG_SCROLLABLE);
    ui_mic(pb, 130, C_BG);
    lv_obj_add_event_cb(pb, on_ptt, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(pb, on_ptt, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(pb, on_ptt, LV_EVENT_PRESS_LOST, NULL);
    ptt[0] = ptt[1] = pb;
    ptt_hint[0] = ptt_hint[1] = label(rc, f24, 0xC4CED8, PTT_HINT);
    lv_obj_set_width(ptt_hint[0], 390);
    lv_obj_set_style_text_align(ptt_hint[0], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ptt_hint[0], LV_ALIGN_TOP_MID, 0, 312);
    ptt_bar[0] = ptt_bar[1] = lv_bar_create(rc);
    lv_obj_set_size(ptt_bar[0], 220, 10);
    lv_obj_align(ptt_bar[0], LV_ALIGN_TOP_MID, 0, 358);
    lv_bar_set_range(ptt_bar[0], 0, 60);
    lv_obj_set_style_bg_color(ptt_bar[0], lv_color_hex(C_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_color(ptt_bar[0], lv_color_hex(C_TEAL), LV_PART_INDICATOR);
    spin = lv_spinner_create(rc);
    lv_obj_set_size(spin, 30, 30);
    lv_obj_align(spin, LV_ALIGN_TOP_MID, 0, 380);
    lv_obj_set_style_arc_color(spin, lv_color_hex(C_TEAL), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(spin, lv_color_hex(C_LINE), LV_PART_MAIN);
    lv_obj_set_style_arc_width(spin, 5, LV_PART_INDICATOR); lv_obj_set_style_arc_width(spin, 5, LV_PART_MAIN);
    lv_obj_add_flag(spin, LV_OBJ_FLAG_HIDDEN);
    lbl_status = label(rc, f18, C_DIM, "");
    lv_obj_set_width(lbl_status, 380);
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(lbl_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lbl_status, LV_ALIGN_TOP_MID, 0, 416);

    // --- bottom row: type instead, or point the camera ---
    static const char *const BT[2] = { LV_SYMBOL_KEYBOARD "   Escribir en pantalla", LV_SYMBOL_IMAGE "   Cámara · point and translate" };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_obj_create(scr);
        plain(b, C_BG);
        lv_obj_set_size(b, 610, 64); lv_obj_set_pos(b, 20 + i * 630, 598);
        lv_obj_set_style_radius(b, 18, 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(C_LINE), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_PANEL), LV_STATE_PRESSED);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *l = label(b, f24, C_TEXT, BT[i]); lv_obj_center(l);
        lv_obj_add_event_cb(b, i ? on_open_cam : on_open_type, LV_EVENT_CLICKED, NULL);
    }

    refresh_ptt_labels();
    lv_timer_create(tick, 100, NULL);
    home_init();
    splash();
    unlock();
}

// ---------- remotes (remotes.c; display lock held) ----------
void ui_remote_ptt(int side, bool down)
{
    if (down && lv_screen_active() != scr) open_scr(scr);         // a remote press always lands on the translator
    ptt_set(side & 1, down);
}
void ui_remote_pair(int dir)
{
    if (audio_recording() || s_busy) return;
    papp_set_pair((pair_t)((papp_get_pair() + PAIR_COUNT + dir) % PAIR_COUNT));
    refresh_ptt_labels();
    lang_t l, r; pair_langs(papp_get_pair(), &l, &r);
    char b[48]; snprintf(b, sizeof b, "%s ⇄ %s", lang_label(l), lang_label(r)); ui_set_hint(b);
}
void ui_remote_replay(void)
{
    if (s_last && s_last->pcm && !s_busy && !audio_recording()) papp_replay(s_last->pcm, s_last->n, s_last->rate);
}
const char *ui_remote_state(void)
{
    return audio_recording() ? "listen" : s_busy ? "busy" : audio_playing() ? "speak" : "idle";
}
int ui_remote_side(void) { return s_rside; }
