/**
 * ESP32 Local SD Card WAV/PCM Player (MAX98357A I2S DAC + MFRC522 RFID)
 * * Plays Minecraft music disc WAV files directly from an SD Card using the
 * MAX98357A I2S DAC amplifier when an RFID tag is swiped.
 * * Uses separate hardware SPI buses (VSPI for SD Card, HSPI for MFRC522) to
 * guarantee bus stability. Plays audio using native Espressif I2S driver in
 * a background FreeRTOS task on Core 1 to prevent interface lag and pops.
 */

#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <FS.h>
#include <MFRC522.h>
#include "driver/i2s.h"
#include "secrets.h"

// Custom Hardware SPI Bus Instances
SPIClass rfidSPI(HSPI); // We use HSPI for MFRC522 (mapped to pins 14, 12, 13)

// Create MFRC522 RFID Reader Instance using HSPI
MFRC522 mfrc522(RC522_CS_PIN, RC522_RST_PIN, &rfidSPI);

// Playback State variables
byte lastPlayedUID[7] = {0};
byte lastPlayedSize = 0;

volatile bool isPlaying = false;
volatile bool stopRequested = false;
String currentFilePath = "";
TaskHandle_t audioTaskHandle = NULL;
float audioGain = 0.5f; // Software gain to prevent digital clipping/crackle

// Static Audio Buffers to avoid Task Stack Overflow (ESP32 stack size is in bytes)
static uint8_t monoBuffer[8192];
static uint8_t stereoBuffer[16384];
static uint8_t silenceBuffer[512] = {0};

// Function Declarations
void checkRFID();
void playSong(const char *path);
void stopPlayback();
void setupI2S();
void configureI2S(uint32_t rate, uint16_t bits, uint16_t channels);
bool parseWavFile(File &file, uint32_t &sampleRate, uint16_t &numChannels, uint16_t &bitsPerSample);
void audioTaskCode(void *pvParameters);
void printDirectory(File dir, int numTabs);

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== ESP32 Local SD WAV Player Startup ===");

  // 1. Set up Shutdown/Mute pin first to ensure we start in a muted state
  pinMode(I2S_SD_PIN, OUTPUT);
  digitalWrite(I2S_SD_PIN, LOW); // Muted by default
  Serial.printf("[Hardware] I2S_SD_PIN (Mute) initialized on GPIO %d (Muted)\n", I2S_SD_PIN);

  // 2. Initialize SD Card SPI Bus (Standard SPI / VSPI on native pins 18, 19, 23)
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  pinMode(SD_CS_PIN, OUTPUT);
  digitalWrite(SD_CS_PIN, HIGH);
  
  Serial.print("[SD] Mounting Card on Default SPI CS ");
  Serial.println(SD_CS_PIN);
  // FIX APPLIED: Lowered to stable 16 MHz to prevent SD card read retries/data corruption
  if (!SD.begin(SD_CS_PIN, SPI, 16000000)) { 
    Serial.println("[SD] ERROR: Mounting failed! Check wiring/formatting (FAT32).");
  } else {
    Serial.println("[SD] Mounting successful. File list on SD card:");
    File root = SD.open("/");
    printDirectory(root, 1);
    root.close();
    Serial.println("----------------------------------------");
  }

  // 3. Initialize RFID SPI Bus (rfidSPI / HSPI on native pins 14, 12, 13)
  rfidSPI.begin(RC522_SCK_PIN, RC522_MISO_PIN, RC522_MOSI_PIN, RC522_CS_PIN);
  mfrc522.PCD_Init(RC522_CS_PIN, RC522_RST_PIN);
  Serial.print("[RFID] MFRC522 Initialized on HSPI CS ");
  Serial.print(RC522_CS_PIN);
  Serial.print(", RST ");
  Serial.println(RC522_RST_PIN);

  // 4. Initialize native I2S Driver
  setupI2S();

  // 5. Create background audio task
  xTaskCreatePinnedToCore(
    audioTaskCode,     // Task function
    "AudioTask",       // Name
    4096,              // Stack size (4KB is safe since large buffers are static)
    NULL,              // Parameters
    3,                 // FIX APPLIED: Priority increased to 3 to prevent preemption
    &audioTaskHandle,  // Task handle
    1                  // FIX APPLIED: Moved to App Core 1 to avoid system task interference
  );

  Serial.println("[System] Setup complete. Swipe a music disc card to begin playback.\n");
}

void loop() {
  // Poll RFID reader periodically
  static unsigned long lastRFIDCheck = 0;
  unsigned long rfidInterval = isPlaying ? 100 : 150;
  if (millis() - lastRFIDCheck > rfidInterval) {
    lastRFIDCheck = millis();
    checkRFID();
  }
  delay(2); // yield to prevent watchdog resets
}

/**
 * Handles checking the MFRC522 RFID reader for new tags.
 * Plays the mapped WAV, or stops playback if the same card is swiped again.
 */
void checkRFID() {
  // Look for new RFID/NFC cards
  if ( ! mfrc522.PICC_IsNewCardPresent() ) {
    return;
  }

  // Select one of the cards
  if ( ! mfrc522.PICC_ReadCardSerial() ) {
    return;
  }

  // 1. Print and read scanned UID
  Serial.print("[NFC] Card Detected! UID: ");
  bool isSameCard = true;
  if (mfrc522.uid.size != lastPlayedSize) {
    isSameCard = false;
  }
  for (byte i = 0; i < mfrc522.uid.size; i++) {
    Serial.print(mfrc522.uid.uidByte[i] < 0x10 ? "0" : "");
    Serial.print(mfrc522.uid.uidByte[i], HEX);
    Serial.print(" ");
    if (mfrc522.uid.uidByte[i] != lastPlayedUID[i]) {
      isSameCard = false;
    }
  }
  Serial.println();

  // 2. Toggles STOP if the same card is swiped again during active playback
  if (isSameCard && isPlaying) {
    Serial.println("[NFC] Same card swiped. Stopping audio playback.");
    stopPlayback();
    memset(lastPlayedUID, 0, sizeof(lastPlayedUID));
    lastPlayedSize = 0;
    
    // Halt card communication and stop encryption
    mfrc522.PICC_HaltA();
    mfrc522.PCD_StopCrypto1();
    delay(1500); // 1.5s cooldown to prevent double-swiping
    return;
  }

  // 3. Search card UID inside TAG_MAPPINGS
  bool matchFound = false;
  for (int i = 0; i < TAG_COUNT; i++) {
    bool uidMatch = true;
    for (byte j = 0; j < 7; j++) {
      byte scannedByte = (j < mfrc522.uid.size) ? mfrc522.uid.uidByte[j] : 0;
      if (scannedByte != TAG_MAPPINGS[i].uid[j]) {
        uidMatch = false;
        break;
      }
    }

    if (uidMatch) {
      matchFound = true;
      Serial.print("[NFC] Disc Registered: \"");
      Serial.print(TAG_MAPPINGS[i].discName);
      Serial.println("\"");
      
      // Save current playing card UID
      memcpy(lastPlayedUID, mfrc522.uid.uidByte, mfrc522.uid.size);
      lastPlayedSize = mfrc522.uid.size;
      
      // Start playback
      playSong(TAG_MAPPINGS[i].filePath);
      break;
    }
  }

  // 4. If card is not registered, output copy-paste console output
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
    // Pad to 7 bytes for structural mapping
    for (byte j = mfrc522.uid.size; j < 7; j++) {
      Serial.print(", 0x00");
    }
    Serial.println("}, \"/discname.wav\", \"My Music Disc Name\" },");
  }

  // Halt card communication and stop encryption
  mfrc522.PICC_HaltA();
  mfrc522.PCD_StopCrypto1();
  
  delay(1500); // Cooldown to avoid reading the same card multiple times instantly
}

/**
 * Stop any active playback and trigger playback of the target file in the background task.
 */
void playSong(const char *path) {
  // 1. Stop active playback first (safely awaits task cleanup and fade out)
  stopPlayback();
  
  // 2. Set new file path and notify background task
  currentFilePath = path;
  isPlaying = true;
  
  Serial.printf("[Audio] Playback initiated for: %s\n", path);
}

/**
 * Safely stops the background audio playback and blocks until the task has completed cleanup.
 */
void stopPlayback() {
  if (isPlaying) {
    stopRequested = true;
    // Wait for the task to finish cleaning up and exit the playback loop
    while (isPlaying) {
      delay(10);
    }
    stopRequested = false;
  }
}

/**
 * Configures the legacy I2S driver as a standard 2-channel Stereo DAC.
 */
void setupI2S() {
  i2s_config_t i2s_config = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
    .sample_rate = 22050,                  // Standard default rate
    .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
    .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT, // Stereo channel format (50% duty cycle clock)
    .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .dma_buf_count = 16,                   // FIX APPLIED: Increased from 8 to 16
    .dma_buf_len = 512,                    // FIX APPLIED: Increased from 256 to 512
    .use_apll = true,
    .tx_desc_auto_clear = true,            // Auto-clear DMA descriptors underflow (prevents buzz)
    .fixed_mclk = 0
  };

  i2s_pin_config_t pin_config = {
    .bck_io_num = I2S_BCLK_PIN,
    .ws_io_num = I2S_LRC_PIN,
    .data_out_num = I2S_DOUT_PIN,
    .data_in_num = I2S_PIN_NO_CHANGE
  };

  esp_err_t err = i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
  if (err != ESP_OK) {
    Serial.printf("[Audio] ERROR: Failed to install I2S driver: %d\n", err);
    return;
  }
  
  err = i2s_set_pin(I2S_NUM_0, &pin_config);
  if (err != ESP_OK) {
    Serial.printf("[Audio] ERROR: Failed to configure I2S pins: %d\n", err);
    return;
  }
  
  i2s_zero_dma_buffer(I2S_NUM_0);
  Serial.println("[Audio] I2S Driver successfully installed in Stereo mode.");
}

/**
 * Adjusts the I2S sample rates dynamically, keeping the clock output in Stereo.
 */
void configureI2S(uint32_t rate, uint16_t bits, uint16_t channels) {
  i2s_bits_per_sample_t bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  if (bits == 8) {
    bits_per_sample = I2S_BITS_PER_SAMPLE_8BIT;
  } else if (bits == 16) {
    bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  } else if (bits == 24) {
    bits_per_sample = I2S_BITS_PER_SAMPLE_24BIT;
  } else if (bits == 32) {
    bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  }

  // Always configure the physical hardware clocks to Stereo (I2S_CHANNEL_STEREO)
  // to avoid clock duty cycle asymmetry that causes crackle/sync loss on the MAX98357A.
  esp_err_t err = i2s_set_clk(I2S_NUM_0, rate, bits_per_sample, I2S_CHANNEL_STEREO);
  if (err != ESP_OK) {
    Serial.printf("[Audio] ERROR: Failed to configure clock: %d\n", err);
  }
}

/**
 * Parses WAV file headers dynamically to discover sample rate and channels.
 */
bool parseWavFile(File &file, uint32_t &sampleRate, uint16_t &numChannels, uint16_t &bitsPerSample) {
  char header[12];
  if (file.read((uint8_t*)header, 12) != 12) {
    Serial.println("[WAV] Error: Could not read RIFF header");
    return false;
  }
  
  if (strncmp(header, "RIFF", 4) != 0 || strncmp(header + 8, "WAVE", 4) != 0) {
    Serial.println("[WAV] Error: Invalid RIFF/WAVE file");
    return false;
  }
  
  bool foundFmt = false;
  bool foundData = false;
  
  while (file.available()) {
    char chunkId[4];
    uint32_t chunkSize = 0;
    
    if (file.read((uint8_t*)chunkId, 4) != 4) break;
    if (file.read((uint8_t*)&chunkSize, 4) != 4) break;
    
    if (strncmp(chunkId, "fmt ", 4) == 0) {
      uint16_t audioFormat = 0;
      if (file.read((uint8_t*)&audioFormat, 2) != 2) return false;
      if (file.read((uint8_t*)&numChannels, 2) != 2) return false;
      if (file.read((uint8_t*)&sampleRate, 4) != 4) return false;
      
      // Skip byteRate (4 bytes) and blockAlign (2 bytes)
      uint32_t byteRate;
      uint16_t blockAlign;
      if (file.read((uint8_t*)&byteRate, 4) != 4) return false;
      if (file.read((uint8_t*)&blockAlign, 2) != 2) return false;
      
      if (file.read((uint8_t*)&bitsPerSample, 2) != 2) return false;
      
      if (audioFormat != 1) {
        Serial.printf("[WAV] Error: Unsupported audio format %d (only PCM/1 is supported)\n", audioFormat);
        return false;
      }
      
      // Skip remaining format bytes if format chunk is larger than 16 bytes
      if (chunkSize > 16) {
        file.seek(file.position() + (chunkSize - 16));
      }
      foundFmt = true;
    } 
    else if (strncmp(chunkId, "data", 4) == 0) {
      foundData = true;
      break;
    } 
    else {
      // Unknown/other chunk (e.g. LIST, JUNK) -> Skip
      file.seek(file.position() + chunkSize);
    }
  }
  
  return foundFmt && foundData;
}

/**
 * FreeRTOS task running on Core 0 that streams audio from SD card to I2S.
 * Optimized with fast integer bit-shifting to maximize SD card read speeds.
 */
void audioTaskCode(void *pvParameters) {
  Serial.println("[AudioTask] Background task started on Core " + String(xPortGetCoreID()));
  
  while (true) {
    // 1. Idle state: Write silence continuously to keep the I2S clocks running
    if (!isPlaying) {
      size_t bytesWritten;
      i2s_write(I2S_NUM_0, silenceBuffer, sizeof(silenceBuffer), &bytesWritten, portMAX_DELAY);
      vTaskDelay(pdMS_TO_TICKS(10)); // Yield to prevent CPU starvation
      continue;
    }
    
    // 2. Playback state: Open the file
    File file = SD.open(currentFilePath, FILE_READ);
    if (!file) {
      Serial.printf("[AudioTask] ERROR: Failed to open %s\n", currentFilePath.c_str());
      isPlaying = false;
      continue;
    }
    
    uint32_t sampleRate = 22050;
    uint16_t numChannels = 1;
    uint16_t bitsPerSample = 16;
    
    if (!parseWavFile(file, sampleRate, numChannels, bitsPerSample)) {
      Serial.println("[AudioTask] ERROR: Failed to parse WAV header");
      file.close();
      isPlaying = false;
      continue;
    }
    
    Serial.printf("[AudioTask] Playing WAV: %s | Sample Rate: %d Hz | Channels: %d | Bits: %d\n",
                  currentFilePath.c_str(), sampleRate, numChannels, bitsPerSample);
                  
    configureI2S(sampleRate, bitsPerSample, numChannels);
    i2s_zero_dma_buffer(I2S_NUM_0);
    
    // Start clocks with brief silence
    size_t bytesWritten;
    for (int i = 0; i < 4; i++) {
      i2s_write(I2S_NUM_0, silenceBuffer, sizeof(silenceBuffer), &bytesWritten, portMAX_DELAY);
    }
    
    digitalWrite(I2S_SD_PIN, HIGH); // Unmute
    vTaskDelay(pdMS_TO_TICKS(20));
    
    uint32_t samplesPlayed = 0;
    const uint32_t fadeDurationSamples = (sampleRate * 80) / 1000; // 80ms fade window
    
    bool fadingOut = false;
    uint32_t fadeOutSamplesRemaining = fadeDurationSamples;
    
    const int monoBufferSize = sizeof(monoBuffer);
    size_t totalBytesPlayed = 0;
    
    // --- START OF OPTIMIZED AUDIO LOOP ---
    while (isPlaying && !fadingOut && file.available()) {
      if (stopRequested) {
        fadingOut = true;
        break;
      }
      
      uint32_t bytesLeft = file.available();
      uint32_t samplesLeft = bytesLeft / (2 * numChannels);
      if (samplesLeft < fadeDurationSamples) {
        fadingOut = true;
        break;
      }
      
      if (numChannels == 1) {
        // MONO TRACK HANDLING
        int bytesRead = file.read(monoBuffer, monoBufferSize);
        if (bytesRead > 0) {
          int samplesRead = bytesRead / 2;
          int16_t *monoSamples = (int16_t*)monoBuffer;
          int16_t *stereoSamples = (int16_t*)stereoBuffer;
          
          for (int i = 0; i < samplesRead; i++) {
            int16_t sample = monoSamples[i];
            
            // Apply volume: float math ONLY during the initial brief 80ms fade-in window
            if (samplesPlayed < fadeDurationSamples) {
              float currentGain = audioGain * ((float)samplesPlayed / (float)fadeDurationSamples);
              sample = (int16_t)(sample * currentGain);
            } else {
              // Steady state: Fast integer bit-shift division if gain is 0.5
              if (audioGain == 0.5f) {
                sample = sample >> 1; 
              } else if (audioGain != 1.0f) {
                sample = (int16_t)(sample * audioGain);
              }
            }
            
            stereoSamples[2 * i]     = sample;
            stereoSamples[2 * i + 1] = sample;
            samplesPlayed++;
          }
          
          size_t bw;
          i2s_write(I2S_NUM_0, stereoBuffer, samplesRead * 4, &bw, portMAX_DELAY);
          totalBytesPlayed += bw;
        }
      } else {
        // STEREO TRACK HANDLING
        int bytesRead = file.read(stereoBuffer, sizeof(stereoBuffer));
        if (bytesRead > 0) {
          int samplesRead = bytesRead / 2; // Total individual samples (Left + Right)
          int16_t *stereoSamples = (int16_t*)stereoBuffer;
          
          // Check if we are entirely past the fade-in window for this whole buffer chunk
          if (samplesPlayed >= fadeDurationSamples) {
            if (audioGain == 0.5f) {
              // Blazing fast hardware bit shift for the entire block at once
              for (int i = 0; i < samplesRead; i++) {
                stereoSamples[i] = stereoSamples[i] >> 1;
              }
            } else if (audioGain != 1.0f) {
              // Scale by regular multiplication if you change audioGain later
              for (int i = 0; i < samplesRead; i++) {
                stereoSamples[i] = (int16_t)(stereoSamples[i] * audioGain);
              }
            }
            samplesPlayed += (samplesRead / 2); // Increment frame count (pairs of samples)
          } 
          else {
            // Still in the fade-in window, process samples individually with float math
            for (int i = 0; i < samplesRead; i += 2) {
              uint32_t frameIndex = samplesPlayed;
              float currentGain = audioGain;
              if (frameIndex < fadeDurationSamples) {
                currentGain = audioGain * ((float)frameIndex / (float)fadeDurationSamples);
              }
              
              stereoSamples[i]   = (int16_t)(stereoSamples[i] * currentGain);
              stereoSamples[i+1] = (int16_t)(stereoSamples[i+1] * currentGain);
              samplesPlayed++;
            }
          }
          
          size_t bw;
          i2s_write(I2S_NUM_0, stereoBuffer, bytesRead, &bw, portMAX_DELAY);
          totalBytesPlayed += bw;
        }
      }
    }
    // --- END OF OPTIMIZED AUDIO LOOP ---
    
    // 3. Audio Ramping: Fade-Out logic (Keep your original fade-out block here)
    if (fadingOut && isPlaying) {
      Serial.println("[AudioTask] Fading out...");
      while (fadeOutSamplesRemaining > 0 && file.available()) {
        if (numChannels == 1) {
          int chunkSamples = 128;
          if (chunkSamples > (int)fadeOutSamplesRemaining) chunkSamples = fadeOutSamplesRemaining;
          int bytesRead = file.read(monoBuffer, chunkSamples * 2);
          if (bytesRead <= 0) break;
          
          int samplesRead = bytesRead / 2;
          int16_t *monoSamples = (int16_t*)monoBuffer;
          int16_t *stereoSamples = (int16_t*)stereoBuffer;
          
          for (int i = 0; i < samplesRead; i++) {
            int16_t sample = monoSamples[i];
            float currentGain = audioGain * ((float)fadeOutSamplesRemaining / (float)fadeDurationSamples);
            sample = (int16_t)(sample * currentGain);
            
            stereoSamples[2 * i]     = sample;
            stereoSamples[2 * i + 1] = sample;
            fadeOutSamplesRemaining--;
          }
          size_t bw;
          i2s_write(I2S_NUM_0, stereoBuffer, samplesRead * 4, &bw, portMAX_DELAY);
          totalBytesPlayed += bw;
        } else {
          int chunkSamples = 128;
          if (chunkSamples > (int)fadeOutSamplesRemaining) chunkSamples = fadeOutSamplesRemaining;
          int bytesRead = file.read(stereoBuffer, chunkSamples * 4);
          if (bytesRead <= 0) break;
          
          int samplesRead = bytesRead / 2;
          int16_t *stereoSamples = (int16_t*)stereoBuffer;
          
          for (int i = 0; i < samplesRead; i += 2) {
            float currentGain = audioGain * ((float)fadeOutSamplesRemaining / (float)fadeDurationSamples);
            stereoSamples[i]   = (int16_t)(stereoSamples[i] * currentGain);
            stereoSamples[i+1] = (int16_t)(stereoSamples[i+1] * currentGain);
            fadeOutSamplesRemaining--;
          }
          size_t bw;
          i2s_write(I2S_NUM_0, stereoBuffer, bytesRead, &bw, portMAX_DELAY);
          totalBytesPlayed += bw;
        }
      }
    }
    
    file.close();
    digitalWrite(I2S_SD_PIN, LOW); // Mute
    vTaskDelay(pdMS_TO_TICKS(20));
    i2s_zero_dma_buffer(I2S_NUM_0);
    
    Serial.printf("[AudioTask] Playback stopped. Bytes played: %u\n", totalBytesPlayed);
    
    if (isPlaying && !stopRequested) {
      memset(lastPlayedUID, 0, sizeof(lastPlayedUID));
      lastPlayedSize = 0;
    }
    
    isPlaying = false;
  }
}

/**
 * Diagnostic utility to print all files present on the microSD card.
 */
void printDirectory(File dir, int numTabs) {
  while (true) {
    File entry =  dir.openNextFile();
    if (! entry) {
      break;
    }
    for (uint8_t i = 0; i < numTabs; i++) {
      Serial.print("  ");
    }
    Serial.print("- ");
    Serial.print(entry.name());
    if (entry.isDirectory()) {
      Serial.println("/");
      printDirectory(entry, numTabs + 1);
    } else {
      Serial.print(" (");
      Serial.print(entry.size());
      Serial.println(" bytes)");
    }
    entry.close();
  }
}