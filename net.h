/*
 * net.h - Wi-Fi, Adafruit IO uploads, offline buffering and phone notifications.
 *
 * Everything here runs in its own FreeRTOS task on core 0, so a slow or dead
 * network never delays the door/pad logic or the buzzer in loop().
 */
#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <esp_system.h>
#include <time.h>
#include "secrets.h"
#include "certs.h"
#include "payload.h"

static const char *BACKLOG_FILE = "/backlog.bin";
static const size_t BACKLOG_MAX_BYTES = 200000;      // thousands of records, over a day
static const unsigned long PUSH_COOLDOWN_MS = 60000;
// Free plan: 30 data points per minute. A record is up to 5 points.
static const int RECORDS_PER_MINUTE = 5;

static QueueHandle_t sampleQueue;
static uint32_t netBootId, netBootCount;
static uint8_t netResetCode;
static volatile unsigned long netAliveMs = 0;        // watched by loop()
static bool fsReady = false;
static size_t backlogOffset = 0;
static Preferences netPrefs;         // keeps the replay position across reboots
static bool hasBacklog = false;      // remembered, so we don't keep probing for the file
static unsigned long sentAt[RECORDS_PER_MINUTE];     // times of the latest uploads
static int sentIndex = 0, sentCount = 0;
static unsigned long pauseStart = 0, pauseMs = 0;    // back-off after a failure

inline uint32_t epochNow() {
  time_t t = time(nullptr);
  return t > 1700000000 ? (uint32_t)t : 0;
}

inline bool uploadAllowed() {
  if (WiFi.status() != WL_CONNECTED || millis() - pauseStart < pauseMs) return false;
  // Allowed if the oldest of the last N uploads was more than a minute ago
  return sentCount < RECORDS_PER_MINUTE || millis() - sentAt[sentIndex] > 60000;
}

// True when the record is finished with (accepted, or rejected as unusable).
inline bool uploadRecord(Sample s) {
  uint32_t now = epochNow();
  if (!s.epoch && now && s.bootId == netBootId) s.epoch = now - (millis() - s.upMs) / 1000;
  uint32_t lateS = (s.epoch && now > s.epoch) ? now - s.epoch : 0;

  static char body[700];
  buildPayload(body, sizeof(body), s, lateS);

  WiFiClientSecure client;
  client.setCACert(AIO_ROOT_CA);
  client.setHandshakeTimeout(10);
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  String url = String("https://io.adafruit.com/api/v2/") + AIO_USERNAME + "/groups/uohmk/data";
  int code = 0;
  if (http.begin(client, url)) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-AIO-Key", AIO_KEY);
    code = http.POST(body);
    http.end();
  }

  sentAt[sentIndex] = millis();
  sentIndex = (sentIndex + 1) % RECORDS_PER_MINUTE;
  if (sentCount < RECORDS_PER_MINUTE) sentCount++;

  if (code == 200 || code == 201) {
    pauseMs = 0;
    return true;
  }
  Serial.printf("[NET] Upload failed: HTTP %d\n", code);
  pauseStart = millis();
  pauseMs = (code == 429) ? 60000 : 10000;           // 429 = throttled
  return code == 400 || code == 422;
}

inline bool sendPush(const String &message) {
  if (WiFi.status() != WL_CONNECTED || epochNow() == 0) return false;  // TLS needs a clock
  WiFiClientSecure client;
  client.setCACert(NTFY_ROOT_CA);
  client.setHandshakeTimeout(10);
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  if (!http.begin(client, String("https://ntfy.sh/") + NTFY_TOPIC)) return false;
  http.addHeader("Title", "UhOhMyKeys: you forgot your keys!");
  http.addHeader("Priority", "high");
  http.addHeader("Tags", "key,rotating_light");
  int code = http.POST(message);
  http.end();
  Serial.printf("[NET] Phone notification HTTP %d\n", code);
  return code == 200;
}

inline void appendBacklog(const Sample &s) {
  if (!fsReady) return;
  File f = LittleFS.open(BACKLOG_FILE, "a");
  if (!f) return;
  if (f.size() < BACKLOG_MAX_BYTES)                  // when full, drop newest
    f.write((const uint8_t *)&s, sizeof(s));
  f.close();
  hasBacklog = true;
}

// Uploads the oldest buffered record. report.py ignores any duplicate, which can
// happen if power fails just after an upload.
inline void flushBacklog() {
  File f = LittleFS.open(BACKLOG_FILE, "r");
  if (!f) return;
  Sample s;
  f.seek(backlogOffset);
  bool valid = f.read((uint8_t *)&s, sizeof(s)) == sizeof(s) && s.magic == RECORD_MAGIC;
  size_t size = f.size();
  f.close();

  if (valid && uploadRecord(s)) {
    backlogOffset += sizeof(s);
    netPrefs.putUInt("off", backlogOffset);
  }
  if (!valid || backlogOffset >= size) {
    LittleFS.remove(BACKLOG_FILE);
    backlogOffset = 0;
    netPrefs.putUInt("off", 0);
    hasBacklog = false;
    Serial.println("[NET] Backlog cleared");
  }
}

inline void netTask(void *) {
  // TLS handshakes can occupy core 0 past the 5 s idle watchdog.
  // A truly stuck task is still caught by the netAliveMs check in loop().
  disableCore0WDT();
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");

  unsigned long lastWifiOk = millis(), lastPushTry = 0, lastPushOk = 0;
  bool pushPending = false;
  unsigned long alarmMs = 0;

  for (;;) {
    netAliveMs = millis();

    if (WiFi.status() == WL_CONNECTED) {
      lastWifiOk = millis();
    } else if (millis() - lastWifiOk > 30000) {
      Serial.println("[NET] Wi-Fi down, restarting connection");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
      lastWifiOk = millis();
    }

    Sample s;
    bool got = xQueueReceive(sampleQueue, &s, pdMS_TO_TICKS(500)) == pdTRUE;
    if (got && s.event == EV_ALARM &&
        (lastPushOk == 0 || millis() - lastPushOk > PUSH_COOLDOWN_MS)) {
      pushPending = true;
      alarmMs = s.upMs;
      lastPushTry = 0;
    }

    // The phone alert goes first: it is the time-critical part.
    if (pushPending && (lastPushTry == 0 || millis() - lastPushTry > 10000)) {
      lastPushTry = millis();
      unsigned long ageS = (millis() - alarmMs) / 1000;
      String msg = "The door opened while your keys were still on the tray.";
      if (ageS > 30) msg += " (Delayed: this happened " + String(ageS) + " s ago.)";
      if (sendPush(msg)) {
        pushPending = false;
        lastPushOk = millis();
      }
    }

    // Keep order: while a backlog exists, new records join the end of it.
    if (got && (hasBacklog || !uploadAllowed() || !uploadRecord(s))) {
      appendBacklog(s);
    } else if (!got && hasBacklog && uploadAllowed()) {
      flushBacklog();
    }
  }
}

inline void startNetworking(uint32_t bootCount) {
  netBootCount = bootCount;
  netBootId = esp_random() >> 1;
  netResetCode = esp_reset_reason();
  fsReady = LittleFS.begin(true);   // formats on first use
  if (!fsReady) Serial.println("[NET] LittleFS failed: no offline buffering");
  hasBacklog = fsReady && LittleFS.exists(BACKLOG_FILE);   // left over from last boot
  netPrefs.begin("uohmknet", false);
  backlogOffset = hasBacklog ? netPrefs.getUInt("off", 0) : 0;
  sampleQueue = xQueueCreate(32, sizeof(Sample));
  netAliveMs = millis();
  xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, nullptr, 0);
}

// Never blocks. If the queue is full the record is lost and shows as a seq gap.
inline void queueSample(Sample s) {
  s.magic = RECORD_MAGIC;
  s.bootId = netBootId;
  s.bootCount = netBootCount;
  s.reset = netResetCode;
  xQueueSend(sampleQueue, &s, 0);
}
