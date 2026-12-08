// 10-xiao-s3-i2c-scan
// Lists every device that answers on the I2C bus of a Seeed XIAO ESP32-S3,
// names the ones we expect for pcbs board 001, and repeats every 5 seconds
// so you can plug parts in and out and watch the list change.
//
// Wiring (XIAO pin -> module pin), same for the sensor combo and the OLED:
//   3V3        -> VCC / VIN
//   GND        -> GND
//   D4 (GPIO5) -> SDA
//   D5 (GPIO6) -> SCL

#include <Wire.h>

const unsigned long SCAN_EVERY_MS = 5000;

// What we expect to see. Anything else is printed as "unknown".
const char *nameFor(uint8_t addr) {
  switch (addr) {
    case 0x38: return "AHT20 (temperature + humidity)";
    case 0x76: return "BMP280 (pressure), SDO low";
    case 0x77: return "BMP280 (pressure), SDO high";
    case 0x3C: return "OLED SSD1306";
    case 0x3D: return "OLED SSD1306 (alternate address)";
    case 0x70: return "PaHub I2C mux";
    default:   return "unknown";
  }
}

void scanBus() {
  int found = 0;
  Serial.println("Scanning 0x08..0x77 ...");

  for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
    Wire.beginTransmission(addr);
    uint8_t err = Wire.endTransmission();  // 0 = a device ACKed this address

    if (err == 0) {
      Serial.printf("  0x%02X  %s\n", addr, nameFor(addr));
      found++;
    } else if (err == 4) {
      Serial.printf("  0x%02X  bus error (check wiring)\n", addr);
    }
  }

  if (found == 0) {
    Serial.println("  nothing found: check 3V3/GND, and that SDA/SCL are not swapped");
  } else {
    Serial.printf("%d device(s) found\n", found);
  }
  Serial.println();
}

void setup() {
  Serial.begin(115200);
  // The XIAO's USB serial needs a moment after reset; wait up to 3 s for the monitor.
  unsigned long start = millis();
  while (!Serial && millis() - start < 3000) {
    delay(10);
  }

  Wire.begin(SDA, SCL);  // XIAO ESP32-S3 defaults: SDA = GPIO5 (D4), SCL = GPIO6 (D5)
  Wire.setClock(100000); // 100 kHz standard mode: the most forgiving speed for breadboards

  Serial.printf("\nXIAO ESP32-S3 I2C scanner  (SDA=GPIO%d, SCL=GPIO%d)\n\n", SDA, SCL);
}

void loop() {
  scanBus();
  delay(SCAN_EVERY_MS);
}
