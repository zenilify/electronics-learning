#pragma once
#include <stdbool.h>
// Bluetooth LE (PAPP OS 0.5.0). The radio and the BLE controller are on the ESP32-C6 (esp_hosted coprocessor built
// with Bluetooth, HCI over the SDIO link); the NimBLE host runs here on the P4.
void ble_start(void);              // net_start(), after esp_hosted is up. Logs and returns if the C6 has no controller.
bool ble_ready(void);              // host and controller in sync (an address was read)
const char *ble_addr(void);        // "AA:BB:CC:DD:EE:FF" or ""
int  ble_scan(int seconds);        // passive scan; 0 = started, <0 = refused. Result: log line + ble_seen()
int  ble_seen(void);               // advertisers counted by the last scan (-1 = none run yet)
bool ble_scanning(void);
