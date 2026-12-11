/*
  FontBurner_24LC512.ino
  UNO R4 WiFi + four 24LC512 chips.
  Receives 12x12 GB2312 font data over USB serial and writes it to 0x50-0x52.

  Serial protocol:
    Host sends ASCII "BEGIN\n"
    Device replies "READY\n"
    Repeat until FONT_SIZE:
      uint16_t payload length, little-endian (1..128)
      payload bytes
      Device replies one byte 0x06 (ACK)
    Device writes marker at 0x52:0xFFF0 and prints "DONE\n"
*/
#include <Arduino.h>
#include <Wire.h>

static const uint8_t FONT_FIRST_ADDR = 0x50;
static const uint32_t FONT_CHARS = 87UL * 94UL;
static const uint8_t FONT_BYTES = 24;
static const uint32_t FONT_SIZE = FONT_CHARS * FONT_BYTES; // 196272 bytes
static const uint16_t PAGE_SIZE = 128;
static const uint8_t I2C_CHUNK = 28;
static uint8_t packet[128];

bool readExact(uint8_t *dst, size_t n, uint32_t timeoutMs = 15000) {
  size_t got = 0;
  uint32_t start = millis();
  while (got < n && millis() - start < timeoutMs) {
    while (Serial.available() && got < n) dst[got++] = (uint8_t)Serial.read();
  }
  return got == n;
}

bool writeEeprom(uint8_t dev, uint16_t address, const uint8_t *src, size_t len) {
  while (len) {
    size_t n = len;
    size_t pageRemain = PAGE_SIZE - (address % PAGE_SIZE);
    if (n > pageRemain) n = pageRemain;
    if (n > I2C_CHUNK) n = I2C_CHUNK;
    Wire.beginTransmission(dev);
    Wire.write((uint8_t)(address >> 8));
    Wire.write((uint8_t)address);
    for (size_t i = 0; i < n; ++i) Wire.write(src[i]);
    if (Wire.endTransmission() != 0) return false;
    delay(5);
    address += n;
    src += n;
    len -= n;
  }
  return true;
}

bool writeFont(uint32_t offset, const uint8_t *src, size_t len) {
  if (offset + len > FONT_SIZE) return false;
  while (len) {
    uint8_t dev = FONT_FIRST_ADDR + (offset / 65536UL);
    uint16_t address = (uint16_t)(offset % 65536UL);
    size_t n = len;
    if (n > 65536UL - address) n = 65536UL - address;
    if (!writeEeprom(dev, address, src, n)) return false;
    offset += n;
    src += n;
    len -= n;
  }
  return true;
}

bool writeMarker() {
  const uint8_t marker[8] = {'F','N','T','1','2','X','1','2'};
  return writeEeprom(0x52, 0xFFF0, marker, sizeof(marker));
}

void burnFont() {
  Serial.println(F("READY"));
  uint32_t offset = 0;
  uint32_t lastReport = 0;
  while (offset < FONT_SIZE) {
    uint8_t hdr[2];
    if (!readExact(hdr, 2)) { Serial.println(F("ERR HEADER_TIMEOUT")); return; }
    uint16_t n = (uint16_t)hdr[0] | ((uint16_t)hdr[1] << 8);
    if (n == 0 || n > sizeof(packet) || offset + n > FONT_SIZE) {
      Serial.println(F("ERR BAD_LENGTH")); return;
    }
    if (!readExact(packet, n)) { Serial.println(F("ERR DATA_TIMEOUT")); return; }
    if (!writeFont(offset, packet, n)) { Serial.println(F("ERR EEPROM_WRITE")); return; }
    offset += n;
    Serial.write((uint8_t)0x06); // ACK this packet
    if (offset - lastReport >= 8192 || offset == FONT_SIZE) {
      lastReport = offset;
      // Progress is intentionally not printed mid-stream; ACK keeps protocol synchronized.
    }
  }
  if (!writeMarker()) { Serial.println(F("ERR MARKER_WRITE")); return; }
  Serial.println(F("DONE"));
}

void setup() {
  Serial.begin(115200);
  Wire.begin();
  Wire.setClock(400000);
  delay(500);
  Serial.println(F("24LC512 GB2312 12x12 FONT BURNER"));
  Serial.println(F("Type BEGIN from the uploader to start."));
}

void loop() {
  static char command[16];
  static uint8_t pos = 0;
  while (Serial.available()) {
    char ch = (char)Serial.read();
    if (ch == '\r') continue;
    if (ch == '\n') {
      command[pos] = 0;
      if (strcmp(command, "BEGIN") == 0) burnFont();
      pos = 0;
    } else if (pos + 1 < sizeof(command)) {
      command[pos++] = ch;
    }
  }
}
