#ifndef SECRETS_H
#define SECRETS_H

#include <Arduino.h>

// ==========================================
// 1. Wi-Fi Configuration
// ==========================================
const char* WIFI_SSID = "Colby’s Network";
const char* WIFI_PASSWORD = "Alexander1";

// ==========================================
// 2. Spotify API Credentials
// ==========================================
const char* SPOTIFY_CLIENT_ID = "dd3cc2ccf57648b4b9e96565cc103ecc";
const char* SPOTIFY_CLIENT_SECRET = "65732fcd5c8342c1bffcf7a7d362d273";
const char* SPOTIFY_REFRESH_TOKEN = "AQCt2dY1-Glp3vj9_pjG0oDGgG6kx34K-aKoTKzcvXtD-7oXX_oL8cMcv8bcwUbPBfkiAp2o_ztJeKSrxwsIVeGZk6gFcTgLcjiBpJ1_flP636o8Xrxu4gduQzAH9LqJPls";

// ==========================================
// 3. Playback Configuration
// ==========================================
// The friendly name of your target Spotify Connect device (e.g., "Colby's Echo Dot").
// The ESP32 will dynamically query Spotify's API and resolve this name to the correct Device ID hash at runtime!
// Leave empty "" to play on whatever device is currently active on your account.
const char* SPOTIFY_TARGET_DEVICE_NAME = "Colby's Echo Dot"; 

// ==========================================
// 4. NFC Tag to Spotify Track Mappings
// ==========================================
struct NFCTagMapping {
  byte uid[7];          // Supports both 4-byte and 7-byte RFID/NFC tag UIDs
  const char* trackUri; // Mapped Spotify track, album, or playlist URI
  const char* cardName; // Friendly name for debug logging
};

// Define your cards/tags and the Spotify track URIs they should trigger.
// When you swipe a new card, its UID will print in the Serial Monitor.
// Copy those hex bytes and add a new mapping line below!
const NFCTagMapping TAG_MAPPINGS[] = {
  { {0x2A, 0xD3, 0x22, 0x56}, "spotify:track:6VK8OMA2FhX4KoS3QCH7rL", "Minecraft-AriaMath" },
  { {0xFC, 0xA1, 0x70, 0x9E}, "spotify:track:3frZl6bno6us1TLjr6PZ4h", "prom queen" },
  { {0x04, 0xC5, 0x58, 0x3A, 0xC9, 0x2A, 0x81}, "spotify:track:3tbwKbrgDNjT4JvM4SVAtz", "Nerf Bastion" },
  { {0x04, 0x6D, 0x6F, 0x3A, 0xC9, 0x2A, 0x81}, "spotify:track:1zyUz3eZ3sytdaR9lfW17q", "Ecoute Cherie" },
  { {0x04, 0x2F, 0xB5, 0x39, 0xC9, 0x2A, 0x81}, "spotify:track:37s8uwIjw72XfMseKJXNOO", "Rockefeller Street" },
  { {0x04, 0x5C, 0xB6, 0x33, 0xC9, 0x2A, 0x81}, "spotify:track:6tDDoYIxWvMLTdKpjFkc1B", "Telepatia" },
  { {0x04, 0xE3, 0xD3, 0x3A, 0xC9, 0x2A, 0x81}, "spotify:track:2ZWlPOoWh0626oTaHrnl2a", "IVY" }
};
const int TAG_COUNT = sizeof(TAG_MAPPINGS) / sizeof(TAG_MAPPINGS[0]);

#endif // SECRETS_H
