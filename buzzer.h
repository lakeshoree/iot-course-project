#pragma once
#include <Arduino.h>

// ==========================================
// REGULAR ALARM BUZZER MODULE
// ==========================================
static int buzzerPin = -1;

// Initialize buzzer pin
inline void initBuzzer(int pin) {
  buzzerPin = pin;
  pinMode(buzzerPin, OUTPUT);
  noTone(buzzerPin);
  digitalWrite(buzzerPin, LOW);
}

// Short chirp for boot confirmation or tare button feedback
inline void playChirp(int durationMs = 80) {
  if (buzzerPin < 0) return;
  tone(buzzerPin, 2700, durationMs);
  delay(durationMs + 20);
  noTone(buzzerPin);
  digitalWrite(buzzerPin, LOW);
}

// Non-blocking standard pulsating alarm (150ms ON, 150ms OFF at 2.7 kHz resonant frequency)
inline void updateAlarmBuzzer() {
  if (buzzerPin < 0) return;
  bool beepPhase = (millis() / 150) % 2;
  if (beepPhase) {
    tone(buzzerPin, 2700);
  } else {
    noTone(buzzerPin);
    digitalWrite(buzzerPin, LOW);
  }
}

// Silence buzzer immediately
inline void silenceAlarmBuzzer() {
  if (buzzerPin < 0) return;
  noTone(buzzerPin);
  digitalWrite(buzzerPin, LOW);
}
