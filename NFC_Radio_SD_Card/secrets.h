#ifndef SECRETS_H
#define SECRETS_H

#include <Arduino.h>

// ==========================================
// 1. Hardware Pin Configurations
// ==========================================

// SD Card SPI Bus (VSPI)
#define SD_CS_PIN    5
#define SD_SCK_PIN   18
#define SD_MISO_PIN  19
#define SD_MOSI_PIN  23

// RC522 RFID SPI Bus (HSPI)
#define RC522_CS_PIN   15
#define RC522_RST_PIN  27
#define RC522_SCK_PIN  14
#define RC522_MISO_PIN 12
#define RC522_MOSI_PIN 13

// MAX98357A I2S DAC Audio
#define I2S_BCLK_PIN 26
#define I2S_LRC_PIN  25
#define I2S_DOUT_PIN 22
#define I2S_SD_PIN   32   // Shutdown/Mute pin (SD) for MAX98357A

// ==========================================
// 2. NFC Tag to Music Disc Mappings
// ==========================================
struct NFCTagMapping {
  byte uid[7];            // Supports both 4-byte and 7-byte RFID/NFC tag UIDs
  const char* filePath;   // Path to the MP3 file on the SD Card (root directory)
  const char* discName;   // Friendly name of the Minecraft music disc
};

// Mappings of your 7 recorded card UIDs to Minecraft Music Discs
const NFCTagMapping TAG_MAPPINGS[] = {
  // Card 1
  { {0x2A, 0xD3, 0x22, 0x56, 0x00, 0x00, 0x00}, "/13.wav", "Minecraft Disc - 13" },
  
  // Card 2
  { {0xFC, 0xA1, 0x70, 0x9E, 0x00, 0x00, 0x00}, "/cat.wav", "Minecraft Disc - cat" },
  
  // Card 3
  { {0x04, 0xC5, 0x58, 0x3A, 0xC9, 0x2A, 0x81}, "/blocks.wav", "Minecraft Disc - blocks" },
  
  // Card 4
  { {0x04, 0x6D, 0x6F, 0x3A, 0xC9, 0x2A, 0x81}, "/chirp.wav", "Minecraft Disc - chirp" },
  
  // Card 5
  { {0x04, 0x2F, 0xB5, 0x39, 0xC9, 0x2A, 0x81}, "/far.wav", "Minecraft Disc - far" },
  
  // Card 6
  { {0x04, 0x5C, 0xB6, 0x33, 0xC9, 0x2A, 0x81}, "/mall.wav", "Minecraft Disc - mall" },

  { {0x04, 0x67, 0x99, 0x3C, 0xC8, 0x2A, 0x81}, "/discname.wav", "A" },

  { {0x04, 0xD7, 0x57, 0x31, 0xC9, 0x2A, 0x81}, "/discname.wav", "D" },

  { {0x04, 0x7D, 0x4B, 0x0D, 0xCC, 0x2A, 0x81}, "/discname.wav", "B" },
  
  { {0x04, 0x96, 0xBE, 0x38, 0xC9, 0x2A, 0x81}, "/discname.wav", "C" },

  { {0x04, 0xFC, 0x8B, 0x3B, 0xC9, 0x2A, 0x81}, "/discname.wav", "E" },

  { {0x04, 0x2C, 0x2E, 0x3B, 0xC9, 0x2A, 0x81}, "/discname.wav", "F" },

  { {0x04, 0x8B, 0x7E, 0x30, 0xC9, 0x2A, 0x81}, "/discname.wav", "H" },

  { {0x04, 0xCF, 0x14, 0x0D, 0xCC, 0x2A, 0x81}, "/discname.wav", "G" },
  // Card 7
  { {0x04, 0xE3, 0xD3, 0x3A, 0xC9, 0x2A, 0x81}, "/mellohi.wav", "Minecraft Disc - mellohi" }
};

const int TAG_COUNT = sizeof(TAG_MAPPINGS) / sizeof(TAG_MAPPINGS[0]);

#endif // SECRETS_H
