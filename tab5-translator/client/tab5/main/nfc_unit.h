// Unit NFC (M5Stack U216, ST25R3916, I2C 0x50) on the Grove port (Port A: G53 SDA, G54 SCL). PAPP OS 0.5.3.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void nfc_unit_start(void);   // turns on the Grove 5 V (not saved), probes 0x50, starts the poll task; safe to call twice
typedef struct {
    bool present;            // the unit answered and M5UnitUnified began
    char uid[32];            // last tag UID (hex, as the library prints it), "" = none yet
    char type[24];           // last tag type (NTAG215, MIFARE Classic 1K, ISO14443-4 ...)
    uint32_t seen_ms;        // esp_timer ms when that tag was last in the field
    uint32_t count;          // tags read since boot (a new placement counts once)
    bool in_field;           // a tag is on the unit right now
} nfc_state_t;
void nfc_unit_state(nfc_state_t *out);
void nfc_unit_scan(void);
void nfc_unit_scan_swapped(void);   // diagnostic: same scan with SDA/SCL swapped   // log every address that ACKs on the Port A bus
#ifdef __cplusplus
}
#endif
