/*
 * payload.h - one telemetry record and how it is written for Adafruit IO.
 * No Arduino dependencies.
 */
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum EventType : uint8_t { EV_BOOT, EV_HEARTBEAT, EV_CHANGE, EV_ALARM, EV_MANUAL };

static const uint16_t RECORD_MAGIC = 0x4B31;

// Stored as-is in the flash backlog, so keep it plain data.
struct Sample {
  uint16_t magic;
  EventType event;
  uint8_t reset;       // esp_reset_reason() of the boot that made the record
  uint32_t bootId;     // random per boot
  uint32_t bootCount;
  uint32_t seq;        // increments per record; holes mean lost data
  uint32_t upMs;       // millis() when sampled
  uint32_t epoch;      // Unix time, 0 if the clock was not synced yet
  bool door, keys, alarm;
  uint16_t adc, mv;
  float grams;         // negative = not calibrated
};

inline const char *resetName(uint8_t code) {
  // Values of esp_reset_reason_t
  static const char *names[] = {"unknown", "power_on", "reset_pin", "software", "crash",
                                "watchdog", "watchdog", "watchdog", "deep_sleep", "brownout"};
  return code < 10 ? names[code] : "other";
}

// Bytes -> lowercase hex. out needs 2 * len + 1 characters.
inline void toHex(const uint8_t *data, size_t len, char *out) {
  static const char *digits = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    out[2 * i] = digits[data[i] >> 4];
    out[2 * i + 1] = digits[data[i] & 0x0F];
  }
  out[2 * len] = '\0';
}

// The log record as plain JSON text. This exact text is what the ATECC608A signs.
// lateS = seconds between sampling and upload. pubHex (or nullptr) is the device
// public key, included in the boot record so a verifier can find it.
inline int buildLogText(char *out, size_t size, const Sample &s, uint32_t lateS, const char *pubHex) {
  static const char *events[] = {"boot", "heartbeat", "change", "alarm", "manual"};
  int n = snprintf(out, size,
    "{\"id\":%lu,\"b\":%lu,\"s\":%lu,\"t\":%lu,\"e\":\"%s\",\"r\":\"%s\",\"up\":%lu,\"mv\":%u,"
    "\"door\":%d,\"keys\":%d,\"alarm\":%d,\"late\":%lu",
    (unsigned long)s.bootId, (unsigned long)s.bootCount, (unsigned long)s.seq,
    (unsigned long)s.epoch, events[s.event <= EV_MANUAL ? s.event : EV_HEARTBEAT], resetName(s.reset),
    (unsigned long)(s.upMs / 1000), s.mv, s.door, s.keys, s.alarm, (unsigned long)lateS);
  if (pubHex && pubHex[0]) n += snprintf(out + n, size - n, ",\"pub\":\"%s\"", pubHex);
  n += snprintf(out + n, size - n, "}");
  return n;
}

// Adds the signature just before the closing brace. A verifier removes
// ,"sig":"<128 hex>" again and checks the signature over the text that remains.
inline void appendSignature(char *text, size_t size, const char *sigHex) {
  size_t len = strlen(text);
  if (len == 0 || text[len - 1] != '}') return;
  snprintf(text + len - 1, size - len + 1, ",\"sig\":\"%s\"}", sigHex);
}

// Body for POST /groups/{group}/data. logText becomes the value of the log feed.
inline int buildPayload(char *out, size_t size, const Sample &s, const char *logText) {
  int n = snprintf(out, size,
    "{\"feeds\":["
    "{\"key\":\"door\",\"value\":\"%d\"},"
    "{\"key\":\"keys\",\"value\":\"%d\"},"
    "{\"key\":\"alarm\",\"value\":\"%d\"},"
    "{\"key\":\"log\",\"value\":\"",
    s.door, s.keys, s.alarm);

  // The log text is JSON inside a JSON string, so its quotes need a backslash
  for (const char *c = logText; *c && n < (int)size - 8; c++) {
    if (*c == '"') out[n++] = '\\';
    out[n++] = *c;
  }
  n += snprintf(out + n, size - n, "\"}");

  if (s.grams >= 0)
    n += snprintf(out + n, size - n, ",{\"key\":\"grams\",\"value\":\"%.1f\"}", s.grams);
  n += snprintf(out + n, size - n, "]");

  if (s.epoch) {       // keeps the original time when a buffered record is replayed
    time_t t = s.epoch;
    struct tm utc;
    gmtime_r(&t, &utc);
    char iso[24];
    strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &utc);
    n += snprintf(out + n, size - n, ",\"created_at\":\"%s\"", iso);
  }
  n += snprintf(out + n, size - n, "}");
  return n;
}
