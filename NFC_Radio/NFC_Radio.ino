/**
 * ESP32 Spotify NFC Controller (NFC Radio)
 * 
 * Controls Spotify playback using the Spotify Web API and an RC522 RFID reader.
 * - Hardware: ESP32 + RC522 RFID Reader (connected via SPI).
 * - API Integration: Caches and refreshes Spotify OAuth 2.0 access token.
 * - Card Swipe: Reads RFID Tag UID, matches it to a Spotify URI in secrets.h,
 *   and starts playback on Spotify.
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <SPI.h>
#include <MFRC522.h>
#include "secrets.h"

// RC522 SPI Pin Configuration
#define RST_PIN   22   // Configurable Reset Pin
#define SS_PIN    5    // Configurable Chip Select Pin (SDA)

// Create instance of MFRC522 reader
MFRC522 mfrc522(SS_PIN, RST_PIN);

// Spotify Access Token Cache
String accessToken = "";
unsigned long accessTokenExpiresAt = 0; // Timestamp (millis) when current access token expires

// Function Declarations
void connectWiFi();
bool getOrRefreshAccessToken();
void triggerSpotifyPlayback(const char* trackUri);
void printAvailableDevices();
void scanNetworks();
String getDeviceIdByName(const String& deviceName);

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== ESP32 Spotify Controller Startup ===");

  // Connect to Wi-Fi
  connectWiFi();

  // Initialize SPI Bus
  SPI.begin();
  Serial.println("[Hardware] SPI Bus initialized.");

  // Initialize MFRC522 Reader
  mfrc522.PCD_Init();
  Serial.println("[Hardware] RC522 RFID Reader initialized.");
  Serial.println("[NFC] Ready. Swipe a card to trigger playback...\n");
}

void loop() {
  // Ensure we are connected to Wi-Fi
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
  }

  // Look for new RFID/NFC cards
  if ( ! mfrc522.PICC_IsNewCardPresent() ) {
    delay(50);
    return;
  }

  // Select one of the cards
  if ( ! mfrc522.PICC_ReadCardSerial() ) {
    delay(50);
    return;
  }

  // 1. Read card UID
  Serial.print("\n[NFC] Card Detected! UID: ");
  for (byte i = 0; i < mfrc522.uid.size; i++) {
    Serial.print(mfrc522.uid.uidByte[i] < 0x10 ? "0" : "");
    Serial.print(mfrc522.uid.uidByte[i], HEX);
    Serial.print(" ");
  }
  Serial.println();

  // 2. Search for card in TAG_MAPPINGS
  bool matchFound = false;
  for (int i = 0; i < TAG_COUNT; i++) {
    bool uidMatch = true;
    // Compare all 7 bytes, treating scanned extra bytes as 0 for 4-byte cards
    for (byte j = 0; j < 7; j++) {
      byte scannedByte = (j < mfrc522.uid.size) ? mfrc522.uid.uidByte[j] : 0;
      if (scannedByte != TAG_MAPPINGS[i].uid[j]) {
        uidMatch = false;
        break;
      }
    }

    if (uidMatch) {
      matchFound = true;
      Serial.print("[NFC] Registered Card Swiped: ");
      Serial.println(TAG_MAPPINGS[i].cardName);
      
      // Trigger Spotify playback for mapped URI
      triggerSpotifyPlayback(TAG_MAPPINGS[i].trackUri);
      break;
    }
  }

  // 3. If card is not registered, output copy-paste config code for secrets.h
  if (!matchFound) {
    Serial.println("[NFC] WARNING: This card is not registered yet!");
    Serial.println("[NFC] Copy and paste this entry into TAG_MAPPINGS inside secrets.h:");
    Serial.print("  {{");
    for (byte j = 0; j < mfrc522.uid.size; j++) {
      Serial.print("0x");
      Serial.print(mfrc522.uid.uidByte[j] < 0x10 ? "0" : "");
      Serial.print(mfrc522.uid.uidByte[j], HEX);
      if (j < mfrc522.uid.size - 1) Serial.print(", ");
    }
    Serial.println("}, \"spotify:track:YOUR_TRACK_URI\", \"My Card Name\"},");
  }

  // Halt PICC (stop reading current card) and stop encryption
  mfrc522.PICC_HaltA();
  mfrc522.PCD_StopCrypto1();

  // 3-second cooldown to prevent repeated HTTP requests while card rests on reader
  Serial.println("[NFC] Cooldown active (3 seconds)...");
  delay(3000);
}

/**
 * Handles Wi-Fi connection and reconnection.
 * Resets Wi-Fi hardware and forces Station mode for stability.
 */
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  Serial.println("\n[Wi-Fi] Resetting Wi-Fi stack...");
  WiFi.disconnect(true); // Clear previous connections
  delay(1000);
  WiFi.mode(WIFI_STA);   // Explicitly set client mode
  delay(500);

  Serial.print("[Wi-Fi] Connecting to SSID: ");
  Serial.println(WIFI_SSID);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[Wi-Fi] Connected successfully!");
    Serial.print("[Wi-Fi] IP Address: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\n[Wi-Fi] Connection timeout.");
    scanNetworks(); // Run network scan to diagnose the environment
  }
}

/**
 * Scans the environment for visible 2.4 GHz Wi-Fi networks.
 * Helpful to diagnose signal strength, SSIDs, and channel availability.
 */
void scanNetworks() {
  Serial.println("[Wi-Fi] Scanning for available 2.4 GHz networks...");
  int n = WiFi.scanNetworks();
  if (n == 0) {
    Serial.println("[Wi-Fi] No networks found. Check your board's antenna or power supply.");
  } else {
    Serial.print("[Wi-Fi] Found ");
    Serial.print(n);
    Serial.println(" networks:");
    for (int i = 0; i < n; ++i) {
      Serial.print("  - ");
      Serial.print(WiFi.SSID(i));
      Serial.print(" (RSSI: ");
      Serial.print(WiFi.RSSI(i));
      Serial.print(" dBm, Channel: ");
      Serial.print(WiFi.channel(i));
      Serial.println(")");
      delay(10);
    }
  }
  Serial.println();
}

/**
 * Helper to extract value of a key from simple JSON strings.
 * Used to avoid external heavy library dependencies like ArduinoJson.
 */
String parseJsonStringValue(const String& json, const String& key) {
  String searchKey = "\"" + key + "\":\"";
  int keyIndex = json.indexOf(searchKey);
  if (keyIndex == -1) {
    // Maybe it's a number key (no quotes around value, e.g. "expires_in":3600)
    searchKey = "\"" + key + "\":";
    keyIndex = json.indexOf(searchKey);
    if (keyIndex == -1) return "";
    
    int start = keyIndex + searchKey.length();
    int end = start;
    while (end < json.length() && (isdigit(json[end]) || json[end] == '-')) {
      end++;
    }
    return json.substring(start, end);
  }
  
  int start = keyIndex + searchKey.length();
  int end = json.indexOf("\"", start);
  if (end == -1) return "";
  return json.substring(start, end);
}

/**
 * Obtains a new Spotify Access Token using OAuth 2.0 refresh token.
 * Caches the token and returns true if a valid token is available.
 */
bool getOrRefreshAccessToken() {
  // Check if we already have a valid cached token (using rollover-safe subtraction)
  if (accessToken.length() > 0 && (long)(accessTokenExpiresAt - millis()) > 10000) {
    return true;
  }

  Serial.println("[Auth] Access token expired or empty. Refreshing token...");

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  
  if (!http.begin(client, "https://accounts.spotify.com/api/token")) {
    Serial.println("[Auth] Connection to Spotify auth server failed.");
    return false;
  }

  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  String postBody = "grant_type=refresh_token"
                    "&refresh_token=" + String(SPOTIFY_REFRESH_TOKEN) +
                    "&client_id=" + String(SPOTIFY_CLIENT_ID) +
                    "&client_secret=" + String(SPOTIFY_CLIENT_SECRET);

  int httpCode = http.POST(postBody);

  if (httpCode == 200) {
    String response = http.getString();
    
    String token = parseJsonStringValue(response, "access_token");
    String expires = parseJsonStringValue(response, "expires_in");
    
    if (token.length() > 0) {
      accessToken = token;
      long expiresInSeconds = expires.length() > 0 ? expires.toInt() : 3600;
      
      accessTokenExpiresAt = millis() + (expiresInSeconds - 60) * 1000;
      
      Serial.println("[Auth] Token refreshed successfully!");
      http.end();
      return true;
    } else {
      Serial.println("[Auth] Error: Could not find access_token in server response.");
    }
  } else {
    Serial.print("[Auth] HTTP POST failed. Error Code: ");
    Serial.println(httpCode);
    if (httpCode > 0) {
      Serial.print("[Auth] Server Response: ");
      Serial.println(http.getString());
    }
  }

  http.end();
  return false;
}

/**
 * Fetches and prints all currently active Spotify Connect devices.
 * Helpful to retrieve the 40-character alphanumeric Device ID hash.
 */
void printAvailableDevices() {
  if (!getOrRefreshAccessToken()) {
    Serial.println("[Devices] Cannot list devices: Authentication failed.");
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (!http.begin(client, "https://api.spotify.com/v1/me/player/devices")) {
    Serial.println("[Devices] Connection failed.");
    return;
  }

  http.addHeader("Authorization", "Bearer " + accessToken);

  int httpCode = http.GET();
  if (httpCode == 200) {
    String response = http.getString();
    Serial.println("\n=== Available Spotify Devices ===");
    Serial.print("[Devices] Raw Server Response: ");
    Serial.println(response);
    
    int searchPos = 0;
    int count = 0;
    while (true) {
      int idIndex = response.indexOf("\"id\":\"", searchPos);
      if (idIndex == -1) break;
      
      int idStart = idIndex + 6;
      int idEnd = response.indexOf("\"", idStart);
      String deviceId = response.substring(idStart, idEnd);
      
      int nameIndex = response.indexOf("\"name\":\"", idEnd);
      String deviceName = "Unknown";
      if (nameIndex != -1) {
        int nameStart = nameIndex + 8;
        int nameEnd = response.indexOf("\"", nameStart);
        deviceName = response.substring(nameStart, nameEnd);
      }
      
      Serial.print("  -> Device Name: \"");
      Serial.print(deviceName);
      Serial.print("\" | Device ID (Hash): ");
      Serial.println(deviceId);
      
      count++;
      searchPos = idEnd;
    }
    if (count == 0) {
      Serial.println("  No active Spotify devices found.");
      Serial.println("  NOTE: Please open Spotify on your phone/PC/Echo Dot and play something first.");
    }
    Serial.println("=================================\n");
  } else {
    Serial.print("[Devices] Failed to fetch devices. HTTP Code: ");
    Serial.println(httpCode);
  }
  http.end();
}

/**
 * Triggers track playback on Spotify.
 * Sends a PUT request to: https://api.spotify.com/v1/me/player/play
 */
void triggerSpotifyPlayback(const char* trackUri) {
  // 1. Ensure token is valid
  if (!getOrRefreshAccessToken()) {
    Serial.println("[Play] Cannot trigger playback: Authentication failed.");
    return;
  }

  // 2. Prepare HTTP connection
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;

  // Construct URL. Include device_id if specified.
  String url = "https://api.spotify.com/v1/me/player/play";
  if (strlen(SPOTIFY_TARGET_DEVICE_NAME) > 0) {
    // Dynamically look up the ID by friendly name
    String devId = getDeviceIdByName(SPOTIFY_TARGET_DEVICE_NAME);
    if (devId.length() > 0) {
      url += "?device_id=" + devId;
      Serial.print("[Play] Resolved target device \"");
      Serial.print(SPOTIFY_TARGET_DEVICE_NAME);
      Serial.print("\" to ID: ");
      Serial.println(devId);
    } else {
      Serial.print("[Play] Warning: Target device \"");
      Serial.print(SPOTIFY_TARGET_DEVICE_NAME);
      Serial.println("\" not found or offline. Trying default active device...");
    }
  } else {
    Serial.println("[Play] Target: Active playback device (default).");
  }

  if (!http.begin(client, url)) {
    Serial.println("[Play] Connection to Spotify player endpoint failed.");
    return;
  }

  // Set authorization and content type headers
  http.addHeader("Authorization", "Bearer " + accessToken);
  http.addHeader("Content-Type", "application/json");

  // Construct JSON Payload for the PUT request using the parameter trackUri
  String payload = "{\"uris\":[\"" + String(trackUri) + "\"]}";
  Serial.print("[Play] Sending Payload: ");
  Serial.println(payload);

  // Send PUT request
  int httpCode = http.PUT(payload);

  // Handle Response Status Codes
  Serial.print("[Play] Spotify API HTTP Response Code: ");
  Serial.println(httpCode);

  if (httpCode == 204 || httpCode == 200) {
    Serial.println("[Play] SUCCESS: Playback started!");
  } else {
    // Print diagnostic guidance based on Spotify status codes
    switch (httpCode) {
      case -1:
        Serial.println("[Play] ERROR -1: Connection failed (URL may be malformed or request timed out).");
        printAvailableDevices();
        break;
      case 401:
        Serial.println("[Play] ERROR 401: Unauthorized. Please check client secrets and refresh token.");
        accessToken = "";
        break;
      case 403:
        Serial.println("[Play] ERROR 403: Forbidden.");
        Serial.println("[Play] NOTE: 1. Spotify Web API controls require a Spotify Premium subscription.");
        Serial.println("[Play]       2. Make sure a Spotify app/device is active or target device is awake.");
        printAvailableDevices();
        break;
      case 404:
        Serial.println("[Play] ERROR 404: Not Found.");
        Serial.println("[Play] NOTE: The targeted Device ID was not found or no active device is currently playing.");
        printAvailableDevices();
        break;
      default:
        Serial.print("[Play] ERROR: ");
        Serial.println(http.getString());
        break;
    }
  }

  http.end();
}

/**
 * Queries Spotify for available devices, searches for the device with the matching 
 * name (friendly name), and returns its active 40-character Device ID hash.
 * Returns an empty string if the device is not found or is offline.
 */
String getDeviceIdByName(const String& deviceName) {
  if (!getOrRefreshAccessToken()) {
    return "";
  }

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (!http.begin(client, "https://api.spotify.com/v1/me/player/devices")) {
    return "";
  }

  http.addHeader("Authorization", "Bearer " + accessToken);

  int httpCode = http.GET();
  String deviceId = "";

  if (httpCode == 200) {
    String response = http.getString();
    
    // Search for the device name wrapped in quotes
    String searchName = "\"" + deviceName + "\"";
    int nameIndex = response.indexOf(searchName);
    
    if (nameIndex != -1) {
      // Find the nearest preceding "id" key
      int idKeyIndex = response.lastIndexOf("\"id\"", nameIndex);
      if (idKeyIndex != -1) {
        // Find the colon after "id"
        int colonIndex = response.indexOf(":", idKeyIndex);
        if (colonIndex != -1 && colonIndex < nameIndex) {
          // Find the opening quote of the device ID value
          int valStart = response.indexOf("\"", colonIndex);
          if (valStart != -1) {
            int valEnd = response.indexOf("\"", valStart + 1);
            if (valEnd != -1) {
              deviceId = response.substring(valStart + 1, valEnd);
            }
          }
        }
      }
    }
  }
  http.end();
  return deviceId;
}
