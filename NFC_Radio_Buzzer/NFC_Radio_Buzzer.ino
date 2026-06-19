/**
 * ESP32 Chiptune Buzzer Radio (Offline NFC Controller)
 * 
 * Plays full 8-bit RTTTL (Nokia Ringtone format) melodies using a passive
 * piezo buzzer when an MFRC522 RFID card is scanned.
 * 
 * Offline version, no Wi-Fi required!
 */

#include <Arduino.h>
#include <SPI.h>
#include <MFRC522.h>
#include "secrets.h"

// RC522 SPI Pin Configuration
#define RST_PIN   22   // Configurable Reset Pin
#define SS_PIN    5    // Configurable Chip Select Pin (SDA)

// Create instance of MFRC522 reader
MFRC522 mfrc522(SS_PIN, RST_PIN);

// Function Declarations
void playRTTTL(const char *p);

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== ESP32 Chiptune Buzzer Radio Startup ===");

  // Configure Buzzer Pin as Output
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  Serial.print("[Hardware] Buzzer initialized on Pin ");
  Serial.println(BUZZER_PIN);

  // Initialize SPI Bus
  SPI.begin();
  Serial.println("[Hardware] SPI Bus initialized.");

  // Initialize MFRC522 Reader
  mfrc522.PCD_Init();
  Serial.println("[Hardware] RC522 RFID Reader initialized.");
  Serial.println("[NFC] Ready. Swipe a card to play a song...\n");
}

void loop() {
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
      
      // Parse the song name from the RTTTL string to print it
      String songName = "";
      const char* p = TAG_MAPPINGS[i].melodyRtttl;
      while (*p && *p != ':') {
        songName += *p;
        p++;
      }
      Serial.print("[Buzzer] Playing RTTTL Song: \"");
      Serial.print(songName);
      Serial.println("\"");
      
      // Play mapped RTTTL melody
      playRTTTL(TAG_MAPPINGS[i].melodyRtttl);
      break;
    }
  }

  // 3. If card is not registered, output copy-paste config code for secrets.h
  if (!matchFound) {
    Serial.println("[NFC] WARNING: This card is not registered yet!");
    Serial.println("[NFC] Copy and paste this entry into TAG_MAPPINGS inside secrets.h:");
    Serial.print("  { {");
    for (byte j = 0; j < mfrc522.uid.size; j++) {
      Serial.print("0x");
      Serial.print(mfrc522.uid.uidByte[j] < 0x10 ? "0" : "");
      Serial.print(mfrc522.uid.uidByte[j], HEX);
      if (j < mfrc522.uid.size - 1) Serial.print(", ");
    }
    Serial.println("}, \"SongName:d=4,o=5,b=120:8c,8d,e\", \"My Card Name\" },");
  }

  // Halt PICC (stop reading current card) and stop encryption
  mfrc522.PICC_HaltA();
  mfrc522.PCD_StopCrypto1();

  // 3-second cooldown to prevent repeated triggers while card rests on reader
  Serial.println("[NFC] Cooldown active (3 seconds)...");
  delay(3000);
}

/**
 * Parses and plays a standard RTTTL string on the passive piezo buzzer.
 * 
 * Formatting spec: "Name:d=duration,o=octave,b=bpm:notes..."
 * 
 * Works 100% offline, self-contained, no external player libraries required.
 */
void playRTTTL(const char *p) {
  byte default_dur = 4;
  byte default_oct = 6;
  int bpm = 63;
  int num;
  long wholenote;
  long duration;
  int note;
  byte scale;

  // 1. Skip song name (everything before the first colon)
  while (*p && *p != ':') p++;
  if (*p == ':') p++; // Skip ':'

  // 2. Parse settings (d=duration, o=octave, b=bpm)
  while (*p && *p != ':') {
    char key = *p;
    p++; // Skip key letter
    if (*p == '=') p++; // Skip '='
    
    num = 0;
    while (*p && isdigit(*p)) {
      num = num * 10 + (*p - '0');
      p++;
    }
    
    if (key == 'd') default_dur = num;
    else if (key == 'o') default_oct = num;
    else if (key == 'b') bpm = num;
    
    if (*p == ',') p++; // Skip comma separating settings
  }
  
  if (*p == ':') p++; // Skip the second ':'

  // Calculate duration of a whole note in milliseconds:
  // BPM = beats (quarter notes) per minute. 
  // Duration of quarter note = 60000ms / BPM.
  // Duration of whole note = 4 * (60000ms / BPM) = 240000ms / BPM.
  wholenote = 240000 / bpm;

  // 3. Parse and play each note in the sequence
  while (*p) {
    // Check for duration prefix (e.g. "8" in "8c")
    num = 0;
    while (*p && isdigit(*p)) {
      num = num * 10 + (*p - '0');
      p++;
    }
    
    if (num) {
      duration = wholenote / num;
    } else {
      duration = wholenote / default_dur; // Fallback to default
    }

    // Parse note character (C, D, E, F, G, A, B or P for Pause)
    note = 0;
    switch (*p) {
      case 'c': case 'C': note = 1; break;
      case 'd': case 'D': note = 3; break;
      case 'e': case 'E': note = 5; break;
      case 'f': case 'F': note = 6; break;
      case 'g': case 'G': note = 8; break;
      case 'a': case 'A': note = 10; break;
      case 'b': case 'B': note = 12; break;
      case 'p': case 'P': default: note = 0; break; // Pause/Rest
    }
    p++;

    // Check for sharp '#' (flat is not standard in RTTTL, standard is sharp)
    if (*p == '#') {
      note++;
      p++;
    }

    // Check for dotted note '.' (increases note duration by 50%)
    if (*p == '.') {
      duration += duration / 2;
      p++;
    }

    // Check for octave override (e.g. "6" in "8c#6")
    if (*p && isdigit(*p)) {
      scale = *p - '0';
      p++;
    } else {
      scale = default_oct; // Fallback to default
    }

    if (*p == ',') p++; // Skip comma separating notes

    // Calculate actual frequency using equal temperament formula:
    // A4 = 440 Hz (octave 4, note index 10).
    int frequency = 0;
    if (note) {
      float f = 440.0 * pow(2.0, (float)(note - 10 + (scale - 4) * 12) / 12.0);
      frequency = (int)f;
    }

    // Play tone on pin
    if (frequency > 0) {
      tone(BUZZER_PIN, frequency, duration);
    } else {
      noTone(BUZZER_PIN);
    }
    
    // Pause between notes to make them distinct (note duration + 30% gap)
    delay(duration * 1.30);
    noTone(BUZZER_PIN);
  }
}
