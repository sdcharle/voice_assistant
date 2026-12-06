// Intercom voice assistant — ESP32 side.
//
// Hold TALK: records from the INMP441 and streams 16 kHz / 16-bit PCM to the
// Pi over HTTP (chunked). Release TALK: the Pi transcribes, asks the LLM,
// speaks the answer with Piper and sends raw PCM back, which we play through
// the MAX98357A into the intercom speaker.
//
//   OFF latched  -> assistant ignores TALK, amp shut down.
//   PRIV latched -> "private" request: the Pi doesn't keep it in history.
//   Press TALK while it's talking -> cuts the reply off and starts listening.
//
// Needs the Arduino-ESP32 core 3.x (uses ESP_I2S.h).

#include <WiFi.h>
#include <ESP_I2S.h>
#include <math.h>
#include "config.h"
#include "secrets.h"   // copy secrets.h.example -> secrets.h

I2SClass mic;
I2SClass spk;
uint32_t spkRate = 0;

// ---------------------------------------------------------------- buttons --

// TALK is a break-before-make SPDT. NC low = released, NO low = held.
// While the blade is between contacts neither is low: keep the last state.
// That is the debounce.
bool talkHeld = false;
bool readTalk() {
  bool nc = digitalRead(PIN_TALK_NC) == LOW;
  bool no = digitalRead(PIN_TALK_NO) == LOW;
  if (no && !nc) talkHeld = true;
  else if (nc && !no) talkHeld = false;
  return talkHeld;
}

// Latching switches: plain time debounce.
struct Latch {
  uint8_t pin; bool stable = false, last = false; uint32_t t = 0;
  explicit Latch(uint8_t p) : pin(p) {}
  bool update() {
    bool v = digitalRead(pin) == LOW;
    if (v != last) { last = v; t = millis(); }
    else if (millis() - t > 30) stable = v;
    return stable;
  }
};
Latch offSw(PIN_OFF), privSw(PIN_PRIV_SNS);

// ---------------------------------------------------------------- speaker --

void ampOn(bool on) { digitalWrite(PIN_AMP_SD, on ? HIGH : LOW); }

void spkSetRate(uint32_t rate) {
  if (rate == spkRate) return;
  if (spkRate) spk.end();
  spk.setPins(PIN_AMP_BCLK, PIN_AMP_LRC, PIN_AMP_DIN);
  // Stereo with the sample duplicated, so it plays whatever channel the
  // amp's SD pin selects.
  if (!spk.begin(I2S_MODE_STD, rate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("speaker I2S init failed");
  }
  spkRate = rate;
}

// Play mono int16 samples (volume applied, duplicated to L+R).
void playMono(const int16_t* s, size_t n) {
  static int16_t st[512];
  while (n) {
    size_t k = n > 256 ? 256 : n;
    for (size_t i = 0; i < k; i++) {
      int16_t v = (int32_t)s[i] * VOLUME_PCT / 100;
      st[2 * i] = st[2 * i + 1] = v;
    }
    spk.write((uint8_t*)st, k * 4);
    s += k; n -= k;
  }
}

void beep(float f0, float f1, int ms) {
  ampOn(true);
  static int16_t buf[256];
  size_t total = (size_t)spkRate * ms / 1000, done = 0;
  float phase = 0;
  while (done < total) {
    size_t k = min((size_t)256, total - done);
    for (size_t i = 0; i < k; i++) {
      float t = (float)(done + i) / total;
      float f = f0 + (f1 - f0) * t;
      float env = t < 0.1f ? t * 10 : (t > 0.8f ? (1 - t) * 5 : 1);
      phase += 2 * PI * f / spkRate;
      buf[i] = (int16_t)(sinf(phase) * 9000 * env);
    }
    playMono(buf, k);
    done += k;
  }
  int16_t z[128] = {0};
  playMono(z, 128);  // flush so the tone isn't clipped
}
void beepListen() { beep(700, 1100, 90); }
void beepDone()   { beep(1100, 700, 90); }
void beepError()  { beep(300, 300, 120); delay(60); beep(300, 300, 120); }

// ---------------------------------------------------------------- network --

bool writeChunk(WiFiClient& c, const uint8_t* d, size_t n) {
  char hdr[12];
  int h = snprintf(hdr, sizeof hdr, "%X\r\n", (unsigned)n);
  return c.write((const uint8_t*)hdr, h) == (size_t)h &&
         c.write(d, n) == n &&
         c.write((const uint8_t*)"\r\n", 2) == 2;
}

bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.reconnect();
  for (int i = 0; i < 50 && WiFi.status() != WL_CONNECTED; i++) delay(100);
  return WiFi.status() == WL_CONNECTED;
}

// ------------------------------------------------------------- talk cycle --

void handleTalk(bool priv) {
  if (!ensureWifi()) { Serial.println("no WiFi"); beepError(); return; }

  WiFiClient c;
  c.setNoDelay(true);
  if (!c.connect(SERVER_HOST, SERVER_PORT)) {
    Serial.println("can't reach server"); beepError(); return;
  }
  spkSetRate(16000);
  beepListen();
  ampOn(false);   // keep the amp quiet while the mic is live

  c.printf("POST /talk HTTP/1.1\r\nHost: %s\r\n"
           "Content-Type: application/octet-stream\r\n"
           "X-Sample-Rate: %d\r\nX-Private: %d\r\n"
           "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n",
           SERVER_HOST, MIC_SAMPLE_RATE, priv ? 1 : 0);

  static int32_t raw[512];
  static int16_t pcm[512];
  uint32_t start = millis();
  bool ok = true;
  while (readTalk() && millis() - start < MAX_RECORD_SECONDS * 1000UL) {
    size_t got = mic.readBytes((char*)raw, sizeof raw) / 4;
    for (size_t i = 0; i < got; i++) {
      int32_t s = raw[i] >> MIC_GAIN_SHIFT;          // 24-bit left-justified
      pcm[i] = s > 32767 ? 32767 : (s < -32768 ? -32768 : s);
    }
    if (got && !writeChunk(c, (uint8_t*)pcm, got * 2)) { ok = false; break; }
  }
  c.print("0\r\n\r\n");
  Serial.printf("recorded %lu ms\n", millis() - start);
  if (!ok) { beepError(); return; }
  beepDone();
  ampOn(false);

  // Wait for the Pi (STT + LLM + TTS takes a few seconds).
  uint32_t t0 = millis();
  while (!c.available() && c.connected() && millis() - t0 < REPLY_TIMEOUT_MS) {
    if (offSw.update()) return;
    delay(10);
  }
  if (!c.available()) { Serial.println("no reply"); beepError(); return; }

  String status = c.readStringUntil('\n');
  int code = status.length() > 12 ? status.substring(9, 12).toInt() : 0;
  long len = -1; uint32_t rate = 22050;
  while (true) {
    String line = c.readStringUntil('\n');
    line.trim();
    if (line.isEmpty()) break;
    String lower = line; lower.toLowerCase();
    if (lower.startsWith("content-length:")) len = line.substring(15).toInt();
    else if (lower.startsWith("x-sample-rate:")) rate = line.substring(14).toInt();
  }
  Serial.printf("HTTP %d, %ld bytes @ %lu Hz\n", code, len, rate);
  if (code == 204) return;              // nothing heard
  if (code != 200) { beepError(); return; }

  spkSetRate(rate);
  ampOn(true);
  static uint8_t buf[1024 + 1];
  size_t carry = 0; long remaining = len;
  bool wasReleased = !readTalk();
  while ((remaining != 0) && (c.connected() || c.available())) {
    // Press TALK again to interrupt.
    bool held = readTalk();
    if (held && wasReleased) break;
    if (!held) wasReleased = true;

    int n = c.read(buf + carry, 1024);
    if (n <= 0) { delay(2); continue; }
    if (remaining > 0) remaining -= n;
    size_t total = carry + n, even = total & ~1u;
    playMono((int16_t*)buf, even / 2);
    carry = total - even;
    if (carry) buf[0] = buf[even];
  }
  int16_t z[256] = {0};
  playMono(z, 256);
  ampOn(false);
  c.stop();
}

// ------------------------------------------------------------ setup/loop --

void setup() {
  Serial.begin(115200);

  // Drive lines: always LOW so the switch contacts pull the sense lines low.
  pinMode(PIN_TALK_COM, OUTPUT); digitalWrite(PIN_TALK_COM, LOW);
  pinMode(PIN_PRIV_DRV, OUTPUT); digitalWrite(PIN_PRIV_DRV, LOW);
  pinMode(PIN_TALK_NC, INPUT_PULLUP);
  pinMode(PIN_TALK_NO, INPUT_PULLUP);
  pinMode(PIN_OFF, INPUT_PULLUP);
  pinMode(PIN_PRIV_SNS, INPUT_PULLUP);

  pinMode(PIN_AMP_SD, OUTPUT); ampOn(false);

  mic.setPins(PIN_MIC_SCK, PIN_MIC_WS, -1, PIN_MIC_SD);
  if (!mic.begin(I2S_MODE_STD, MIC_SAMPLE_RATE, I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    Serial.println("mic I2S init failed");
  }
  spkSetRate(16000);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);          // lower latency
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("WiFi");
  for (int i = 0; i < 100 && WiFi.status() != WL_CONNECTED; i++) { delay(200); Serial.print('.'); }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf(" %s\n", WiFi.localIP().toString().c_str());
    beep(900, 900, 60); delay(40); beep(1200, 1200, 60);   // ready chime
  } else {
    Serial.println(" failed (will keep trying)");
    beepError();
  }
  ampOn(false);
}

void loop() {
  static bool wasHeld = false, lastOff = false, lastPriv = false;
  bool off = offSw.update();
  bool priv = privSw.update();
  bool held = readTalk();

  if (off != lastOff)   { Serial.printf("OFF %s\n", off ? "latched" : "released"); lastOff = off; }
  if (priv != lastPriv) { Serial.printf("PRIV %s\n", priv ? "latched" : "released"); lastPriv = priv; }

  if (!off && held && !wasHeld) {
    Serial.println("TALK");
    handleTalk(priv);
    held = readTalk();   // TALK may have been pressed to interrupt playback
    if (held) { handleTalk(privSw.update()); held = readTalk(); }
  }
  wasHeld = held;
  delay(5);
}
