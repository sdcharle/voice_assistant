#pragma once
// ---------------------------------------------------------------------------
// Pin map. Matches docs/wiring.svg (ESP32-S3 column).
// The sketch picks the block for whichever chip you compile for, so the same
// code works on an ESP32-S3 (SparkFun Thing Plus S3, FireBeetle 2 S3) or a
// classic ESP32 (original FireBeetle). Always confirm against your board's
// silkscreen — boards break out different GPIOs.
// ---------------------------------------------------------------------------

#if CONFIG_IDF_TARGET_ESP32S3
  // Intercom switch harness (the 6 tagged wires)
  #define PIN_TALK_COM   4   // T-COM : driven LOW
  #define PIN_TALK_NC    5   // T-NC  : LOW when TALK released
  #define PIN_TALK_NO    6   // T-NO  : LOW when TALK held
  #define PIN_OFF        7   // OFF   : LOW when OFF latched
  #define PIN_PRIV_DRV  15   // P-DRV : driven LOW
  #define PIN_PRIV_SNS  16   // P-SNS : LOW when PRIV latched

  // INMP441 microphone (I2S RX)
  #define PIN_MIC_SCK   12
  #define PIN_MIC_WS    11
  #define PIN_MIC_SD    10

  // MAX98357A amplifier (I2S TX)
  #define PIN_AMP_BCLK  13
  #define PIN_AMP_LRC   14
  #define PIN_AMP_DIN   21
  #define PIN_AMP_SD    18   // HIGH = amp on, LOW = shutdown (kills idle hiss)

#elif CONFIG_IDF_TARGET_ESP32
  // Classic ESP32 fallback (e.g. original FireBeetle). GPIO 6-11 are flash
  // pins on these chips, so this map avoids them.
  #define PIN_TALK_COM  25
  #define PIN_TALK_NC   26
  #define PIN_TALK_NO   27
  #define PIN_OFF       14
  #define PIN_PRIV_DRV  33
  #define PIN_PRIV_SNS  13

  #define PIN_MIC_SCK   18
  #define PIN_MIC_WS    19
  #define PIN_MIC_SD    34   // input-only pin, fine for mic data

  #define PIN_AMP_BCLK  21
  #define PIN_AMP_LRC   22
  #define PIN_AMP_DIN   23
  #define PIN_AMP_SD    32
#else
  #error "Add a pin map for this chip in config.h"
#endif

// ---------------------------------------------------------------------------
// Audio tuning
// ---------------------------------------------------------------------------
#define MIC_SAMPLE_RATE     16000  // what Whisper wants
#define MIC_GAIN_SHIFT      14     // 16 = unity, 14 = x4, 13 = x8. Lower = louder.
#define MAX_RECORD_SECONDS  20
#define VOLUME_PCT          70     // speaker volume, 0-100
#define REPLY_TIMEOUT_MS    60000  // how long to wait for the Pi to answer

#define SERVER_PORT         8000
