# 10 · XIAO ESP32-S3 I²C scanner

First breadboard step for pcbs board 001 (XIAO ESP32-S3 sensor carrier).
Proves the wiring, finds each module's address, and tells you whether the
modules already carry their own pull-up resistors.

## Parts

- Seeed XIAO ESP32-S3 with headers soldered (the pack shipped them loose)
- AHT20 + BMP280 combo module
- OLED 0.96" I²C (SSD1306)
- Breadboard and jumpers

## Wiring

| XIAO | Modules |
|---|---|
| 3V3 | VCC / VIN |
| GND | GND |
| D4 (GPIO5) | SDA |
| D5 (GPIO6) | SCL |

Both modules hang off the same four wires (a bus).

## Arduino IDE

1. Boards Manager: install **esp32 by Espressif Systems**.
2. Tools → Board → **XIAO_ESP32S3**.
3. Tools → **USB CDC On Boot: Enabled** (otherwise Serial prints go nowhere).
4. Pick the port (`/dev/cu.usbmodem…`), upload, open Serial Monitor at **115200**.

If the upload won't start: hold **B** (BOOT), tap **R** (RESET), release B, upload again.

## Expected output

```
Scanning 0x08..0x77 ...
  0x38  AHT20 (temperature + humidity)
  0x3C  OLED SSD1306
  0x77  BMP280 (pressure), SDO high
3 device(s) found
```

The BMP280 may show at 0x76 instead; both are fine.

## What to note for board 001

- The addresses you saw (goes into the board README).
- **Pull-ups:** with a multimeter on Ω, measure between SDA and 3V3 on each
  module with nothing powered. Roughly 2–10 kΩ means the module has its own
  pull-up. If both modules have them, board 001's 4.7k pull-ups (R4) start
  with their solder jumpers **open**.
