// NFC app (home tile "NFC"): shows what the Unit NFC on the Grove port reads. PAPP OS 0.5.3, 2026-12-14.
// Demo for CriptoUNAM x Bitget: tap a tag / card -> UID and type on screen. Tangem cards show as ISO 14443-4;
// reading their public data (card ID) is the next step. Nothing is stored.
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "ui_priv.h"
#include "nfc_unit.h"

static lv_obj_t *s_scr, *l_state, *l_uid, *l_type, *l_count, *l_hint;
static lv_timer_t *s_tick;

static void tick(lv_timer_t *t)
{
    (void)t;
    if (!s_scr || lv_screen_active() != s_scr) return;
    nfc_state_t st; nfc_unit_state(&st);
    if (!st.present) {
        lv_label_set_text(l_state, "Unit NFC no detectada");
        lv_obj_set_style_text_color(l_state, lv_color_hex(C_RED), 0);
        lv_label_set_text(l_hint, "Conecta la Unit NFC al puerto Grove (Port A) y reinicia");
        return;
    }
    lv_label_set_text(l_state, st.in_field ? "Tarjeta en el lector" : "Acerca una tarjeta o tag");
    lv_obj_set_style_text_color(l_state, lv_color_hex(st.in_field ? C_GREEN : C_DIM), 0);
    lv_label_set_text(l_uid, st.uid[0] ? st.uid : "—");
    lv_label_set_text(l_type, st.type[0] ? st.type : "");
    char b[64]; snprintf(b, sizeof b, "%lu lecturas desde el arranque", (unsigned long)st.count);
    lv_label_set_text(l_count, b);
    lv_label_set_text(l_hint, "Tangem: solo se muestra el tipo y el ID, nunca direcciones ni saldos");
}

void nfc_app_open(void)
{
    if (!s_scr) {
        ui_brand_frame(&s_scr, "NFC", NULL);
        l_state = label(s_scr, f40, C_DIM, "");
        lv_obj_set_pos(l_state, 40, 200);
        l_uid = label(s_scr, f_logo, C_TEXT, "—");
        lv_obj_set_pos(l_uid, 40, 290);
        l_type = label(s_scr, f30, C_TEAL, "");
        lv_obj_set_pos(l_type, 40, 400);
        l_count = label(s_scr, f24, C_DIM, "");
        lv_obj_set_pos(l_count, 40, 470);
        l_hint = label(s_scr, f24, C_DIM, "");
        lv_obj_set_pos(l_hint, 40, 560);
        s_tick = lv_timer_create(tick, 300, NULL);
    }
    open_scr(s_scr);
    tick(NULL);
}
