/*
 * payload.h - one telemetry record and how it is written for Adafruit IO.
 * No Arduino dependencies.
 */
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <time.h>

enum EventType : uint8_t { EV_BOOT, EV_HEARTBEAT, EV_CHANGE, EV_ALARM };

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

// Body for POST /groups/{group}/data. lateS = seconds between sampling and upload.
inline int buildPayload(char *out, size_t size, const Sample &s, uint32_t lateS) {
  static const char *events[] = {"boot", "heartbeat", "change", "alarm"};
  int n = snprintf(out, size,
    "{\"feeds\":["
    "{\"key\":\"door\",\"value\":\"%d\"},"
    "{\"key\":\"keys\",\"value\":\"%d\"},"
    "{\"key\":\"alarm\",\"value\":\"%d\"},"
    "{\"key\":\"log\",\"value\":\"{\\\"id\\\":%lu,\\\"b\\\":%lu,\\\"s\\\":%lu,\\\"t\\\":%lu,"
    "\\\"e\\\":\\\"%s\\\",\\\"r\\\":\\\"%s\\\",\\\"up\\\":%lu,\\\"mv\\\":%u,"
    "\\\"door\\\":%d,\\\"keys\\\":%d,\\\"alarm\\\":%d,\\\"late\\\":%lu}\"}",
    s.door, s.keys, s.alarm,
    (unsigned long)s.bootId, (unsigned long)s.bootCount, (unsigned long)s.seq,
    (unsigned long)s.epoch, events[s.event & 3], resetName(s.reset),
    (unsigned long)(s.upMs / 1000), s.mv, s.door, s.keys, s.alarm, (unsigned long)lateS);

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
