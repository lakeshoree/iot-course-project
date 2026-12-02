/*
 * UhOhMyKeys - IoT Smart Key Reminder System
 * Course: ICS 147 (IoT / Embedded Systems)
 *
 * Hardware:
 *   - 7-Pin SPI OLED Display (SCK:18, SDA:23, RES:17, DC:16, CS:5)
 *   - 20g-2kg FSR Pad on GPIO 34 (ADC1) with 10k pull-down to GND
 *   - Door Sensor (Reed Switch) on GPIO 4 with INPUT_PULLUP
 *   - Buzzer on GPIO 27
 *
 * Modules:
 *   - buzzer.h (Regular pulsating alarm & feedback chirp)
 *   - net.h (Wi-Fi, Adafruit IO uploads, offline buffer, phone notification)
 *   - payload.h (record format)
 *
 * Calibration:
 *   - Hold BOOT for 2 s (or send TARE) with the pad EMPTY
 *   - Send CAL 150 with a known 150 g weight on the pad
 *
 * Credentials (stored in NVS, entered once over serial, never in the source):
 *   PROVISION  - asks for each value in turn, with sensor output paused
 *   CLEAR CREDS - erases all saved credentials
 *   LIVE        - toggles fast status output (useful while tuning or calibrating)
 *   PUSH        - sends a reading to the dashboard right now
 *   PUBKEY      - shows the ATECC608A public key and signing counts
 *   HELP        - lists every command
 */

#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include "buzzer.h"
#include "net.h"
#include "secure.h"

// ==========================================
// PIN & DISPLAY CONFIGURATION
// ==========================================
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

#define OLED_MOSI   23  // SDA -> D23 (SPI MOSI)
#define OLED_CLK    18  // SCK -> D18 (SPI Clock)
#define OLED_DC     16  // DC  -> RX2 (GPIO 16)
#define OLED_RESET  17  // RES -> TX2 (GPIO 17)
#define OLED_CS      5  // CS  -> D5  (GPIO 5)

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &SPI, OLED_DC, OLED_RESET, OLED_CS);
bool oledAvailable = false;

// Sensor & Output Pins
const int PIN_PRESSURE_FSR = 34;   // Analog input: FSR pad (ADC1_CH6)
const int PIN_DOOR         = 4;    // Digital input: Door reed switch
const int PIN_LED          = 2;    // Built-in indicator LED
const int PIN_BUZZER       = 27;   // Audio alarm pin (GPIO 27)
const int PIN_BOOT_BUTTON  = 0;    // On-board BOOT button: hold to re-tare

// ==========================================
// CALIBRATION & THRESHOLDS
// ==========================================
int baselinePressure = 0;
const int SENSITIVITY_OFFSET = 130; // Minimum ADC delta above baseline to detect keys
const unsigned long KEYS_SETTLE_MS = 1500; // Tray state must hold this long
const int HYSTERESIS = 40;         // Prevents flicker right at the threshold
int baselineMv = 0;
float gramsPerMicrosiemens = 0;    // 0 = grams not calibrated yet
const float FSR_PULLDOWN_OHMS = 10000.0;
const float SUPPLY_MV = 3300.0;
const int DOOR_OPEN_VALUE = HIGH;  // INPUT_PULLUP: Open = HIGH, Closed = LOW

// Timing & Debounce
unsigned long lastDebounceTime = 0;
const unsigned long debounceDelay = 50; // ms
int lastDoorReading = LOW;
int stableDoorState = LOW;

// Telemetry output interval
unsigned long lastTelemetryTime = 0;
const unsigned long telemetryInterval = 500; // ms (OLED refresh)

// Serial status lines: on every change and every 5 s, or every 0.5 s after "live"
const unsigned long statusInterval = 5000; // ms
unsigned long lastSerialPrint = 0;
bool liveOutput = false;

// Network records: one every heartbeat, plus one on every state change
const unsigned long heartbeatInterval = 30000; // ms (Adafruit IO rate limit)
unsigned long lastHeartbeat = 0;
uint32_t nextSeq = 0;
bool previousDoor = false, previousKeys = false, previousAlarm = false;
bool firstSample = true;
bool pushRequested = false;      // set by the PUSH command
int lastMv = 0;
Preferences prefs;

// ==========================================
// SENSOR SAMPLING (SMOOTHED)
// ==========================================
int readPressureSmoothed() {
  long sum = 0, sumMv = 0;
  for (int i = 0; i < 16; i++) {
    sum += analogRead(PIN_PRESSURE_FSR);
    sumMv += analogReadMilliVolts(PIN_PRESSURE_FSR);
    delay(2);
  }
  lastMv = sumMv / 16;
  return sum / 16;
}

// ==========================================
// PHYSICAL UNITS & CALIBRATION
// ==========================================
// FSR conductance is roughly proportional to force. Divider: 3V3 - FSR - pin - 10k - GND
float conductanceUs(int mv) {
  float v = constrain((float)mv, 0.0f, SUPPLY_MV - 50);
  return 1e6 * v / (FSR_PULLDOWN_OHMS * (SUPPLY_MV - v));
}

// Approximate grams on the pad, or -1 if not calibrated
float estimateGrams(int mv) {
  if (gramsPerMicrosiemens <= 0) return -1;
  return max(0.0f, (conductanceUs(mv) - conductanceUs(baselineMv)) * gramsPerMicrosiemens);
}

// Stored in flash so a reboot with keys on the tray does not count them as "empty"
void tarePad() {
  Serial.print("[CAL] Taring (pad must be empty)... ");
  long calibSum = 0, mvSum = 0;
  for (int i = 0; i < 20; i++) {
    calibSum += readPressureSmoothed();
    mvSum += lastMv;
    delay(50);
  }
  baselinePressure = calibSum / 20;
  baselineMv = mvSum / 20;
  prefs.putInt("base", baselinePressure);
  prefs.putInt("basemv", baselineMv);
  Serial.printf("done. Baseline: %d (%d mV)\n", baselinePressure, baselineMv);
}

void calibrateGrams(float knownGrams) {
  readPressureSmoothed();
  float delta = conductanceUs(lastMv) - conductanceUs(baselineMv);
  if (knownGrams <= 0 || delta <= 0.5) {
    Serial.println("[CAL] Failed: put the known weight on the pad first");
    return;
  }
  gramsPerMicrosiemens = knownGrams / delta;
  prefs.putFloat("gpus", gramsPerMicrosiemens);
  Serial.printf("[CAL] Saved: %.2f g per uS\n", gramsPerMicrosiemens);
}

// ==========================================
// SERIAL INPUT: COMMANDS AND THE "provision" WIZARD
// ==========================================
static const char *PROV_NAME[]   = {"ssid", "pass", "aiouser", "aiokey", "topic"};
static const char *PROV_PROMPT[] = {"Wi-Fi name (SSID)", "Wi-Fi password ('-' = open network)",
                                    "Adafruit IO username", "Adafruit IO key", "ntfy topic"};
static const bool  PROV_SECRET[] = {true, true, true, true, true};     // replaced by * after Enter
static const int   PROV_COUNT = 5;
static int provStep = -1;                 // -1 = wizard not running
static unsigned long provLastInput = 0;

void promptProvision() {
  Serial.printf("[PROVISION] %s (Enter = keep current):\n", PROV_PROMPT[provStep]);
}

void startProvision() {
  serialQuiet = true;                     // stop sensor output while typing
  provStep = 0;
  provLastInput = millis();
  Serial.println("\n[PROVISION] Sensor output paused. Type CANCEL to stop.");
  promptProvision();
}

void finishProvision(bool saved) {
  provStep = -1;
  serialQuiet = false;                    // sensor output resumes
  Serial.println(saved ? "[PROVISION] Done. Saved to flash:" : "[PROVISION] Cancelled.");
  if (saved) showCreds();
}

void printHelp() {
  Serial.println("\n=== COMMANDS (capitals or lowercase) ===");
  Serial.println("  HELP           show this list");
  Serial.println("  PUSH           send a reading to the dashboard right now");
  Serial.println("  PUBKEY         show the device public key and signing status");
  Serial.println("  TARE           set the empty level (tray must be EMPTY)");
  Serial.println("  CAL <grams>    calibrate grams with a known weight on the tray, e.g. CAL 82");
  Serial.println("  LIVE           switch fast status output on or off");
  Serial.println("  PROVISION      enter Wi-Fi, Adafruit IO and ntfy credentials");
  Serial.println("  CLEAR CREDS    erase all saved credentials");
  Serial.println("  Hold the BOOT button for 2 s: same as TARE");
  Serial.println("=======================================\n");
}

void handleLine(String line) {
  if (provStep >= 0) {
    String word = line;
    word.toUpperCase();
    if (word == "CANCEL") return finishProvision(false);
    if (line.length() > 0) {
      bool open = (provStep == 1 && line == "-");       // empty password
      setCredential(String(PROV_NAME[provStep]) + " " + (open ? "" : line));
    }
    if (++provStep >= PROV_COUNT) finishProvision(true);
    else promptProvision();
    return;
  }
  String cmd = line;
  cmd.toUpperCase();                      // commands work in any case; values keep theirs
  if (cmd == "HELP" || cmd == "?") printHelp();
  else if (cmd == "PUSH") pushRequested = true;
  else if (cmd == "PUBKEY") {
    if (eccSigning) Serial.printf("[ECC] Public key (P-256, X||Y): %s\n[ECC] Signed ok/failed: %lu/%lu\n",
                                  devicePubKeyHex, (unsigned long)sigOk, (unsigned long)sigFail);
    else Serial.println("[ECC] Not signing (chip missing or not provisioned)");
  }
  else if (cmd == "TARE") tarePad();
  else if (cmd.startsWith("CAL ")) calibrateGrams(line.substring(4).toFloat());
  else if (cmd == "PROVISION") startProvision();
  else if (cmd == "LIVE") {
    liveOutput = !liveOutput;
    Serial.println(liveOutput ? "[INFO] Live output ON (every 0.5 s). Type LIVE to slow it down."
                              : "[INFO] Live output OFF (on change and every 5 s).");
  }
  else if (cmd == "CLEAR CREDS") clearCreds();
  else if (cmd.length()) Serial.println("[INFO] Unknown command. Type HELP for the list.");
}

void handleCalibrationInput() {
  static String cmd;
  static char prevTerminator = 0;
  if (provStep >= 0 && millis() - provLastInput > 120000) finishProvision(false);   // forgot about it

  while (Serial.available()) {
    char c = Serial.read();
    provLastInput = millis();
    if (c == '\n' || c == '\r') {
      if (prevTerminator && prevTerminator != c) {      // second half of a CR+LF pair
        prevTerminator = 0;
        continue;
      }
      prevTerminator = c;
      if (provStep >= 0 && PROV_SECRET[provStep] && cmd.length()) {
        Serial.print("\r\x1b[2K");                       // erase the line you just typed...
        for (size_t i = 0; i < cmd.length(); i++) Serial.print('*');   // ...and show stars instead
      }
      Serial.println();
      String line = cmd;
      cmd = "";
      line.trim();
      handleLine(line);
      continue;
    }
    prevTerminator = 0;
    if (c == 8 || c == 127) {                            // backspace
      if (cmd.length()) {
        cmd.remove(cmd.length() - 1);
        Serial.print("\b \b");
      }
    } else if (cmd.length() < 150) {
      cmd += c;
      Serial.print(c);                                   // the board echoes what you type
    }
  }

  static unsigned long pressedSince = 0;
  static bool handled = false;
  if (digitalRead(PIN_BOOT_BUTTON) == LOW) {
    if (pressedSince == 0) pressedSince = millis();
    if (!handled && millis() - pressedSince > 2000) {
      handled = true;
      tarePad();
      playChirp();
    }
  } else {
    pressedSince = 0;
    handled = false;
  }
}

// ==========================================
// SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println("\n[INIT] UhOhMyKeys Controller booting...");

  // Configure I/O Pins
  pinMode(PIN_DOOR, INPUT_PULLUP);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);

  // Initialize Buzzer Module & Play Startup Chirp
  initBuzzer(PIN_BUZZER);
  playChirp();

  // Initialize Hardware SPI OLED
  SPI.begin(OLED_CLK, -1, OLED_MOSI, OLED_CS);
  if (display.begin(SSD1306_SWITCHCAPVCC)) {
    oledAvailable = true;
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);
    display.setCursor(10, 18);
    display.println("UhOhMyKeys v1.0");
    display.setCursor(10, 34);
    display.println("Calibrating...");
    display.display();
  }

  // Load calibration; only tare automatically on the very first boot
  prefs.begin("uohmk", false);
  gramsPerMicrosiemens = prefs.getFloat("gpus", 0);
  if (prefs.isKey("base")) {
    baselinePressure = prefs.getInt("base");
    baselineMv = prefs.getInt("basemv");
  } else {
    tarePad();
  }
  Serial.printf("[INIT] Baseline: %d, Threshold: %d\n",
                baselinePressure, baselinePressure + SENSITIVITY_OFFSET);

  uint32_t bootCount = prefs.getUInt("boots", 0) + 1;
  prefs.putUInt("boots", bootCount);
  initSecureElement();                    // read-only: never writes or locks the chip
  startNetworking(bootCount);

  if (oledAvailable) {
    display.clearDisplay();
    display.setCursor(10, 26);
    display.println("System Ready");
    display.display();
    delay(600);
  }

  enableLoopWDT();  // reboot if loop() ever hangs
  Serial.println("[INFO] Sensor telemetry active. Type HELP for commands.\n");
}

// ==========================================
// OLED DISPLAY ROUTINE
// ==========================================
void updateOLED(bool doorOpen, bool keysOnPad, bool isAlert, int rawFSR, int threshold) {
  if (!oledAvailable) return;

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  // Header
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("UhOhMyKeys: ");
  display.print(isAlert ? "ALARM" : "MONITOR");
  display.drawLine(0, 10, 128, 10, SSD1306_WHITE);

  // Door status
  display.setCursor(0, 16);
  display.print("Door:     ");
  display.print(doorOpen ? "OPEN" : "CLOSED");

  // Network status (small, right side)
  display.setCursor(104, 16);
  display.print(WiFi.status() == WL_CONNECTED ? "WiFi" : "----");

  // Key tray status
  display.setCursor(0, 28);
  display.print("Tray:     ");
  display.print(keysOnPad ? "PRESENT" : "EMPTY");

  // Telemetry details
  display.setCursor(0, 40);
  display.printf("ADC: %4d (Th: %d)", rawFSR, threshold);

  // Status line
  display.drawLine(0, 52, 128, 52, SSD1306_WHITE);
  display.setCursor(0, 55);
  if (isAlert) {
    display.print("STATE: KEYS FORGOTTEN");
  } else {
    display.print("STATE: NORMAL");
  }

  display.display();
}

// ==========================================
// MAIN LOOP
// ==========================================
void loop() {
  handleCalibrationInput();
  unsigned long currentMillis = millis();

  // 1. Debounce Door Switch
  int rawDoorReading = digitalRead(PIN_DOOR);
  if (rawDoorReading != lastDoorReading) {
    lastDebounceTime = currentMillis;
  }
  if ((currentMillis - lastDebounceTime) > debounceDelay) {
    stableDoorState = rawDoorReading;
  }
  lastDoorReading = rawDoorReading;

  bool isDoorOpen = (stableDoorState == DOOR_OPEN_VALUE);

  // 2. Sample Pressure Sensor (FSR)
  int currentFSR = readPressureSmoothed();
  int activeThreshold = baselinePressure + SENSITIVITY_OFFSET;
  // Only accept a new tray state once it has held steady, so a noisy reading
  // near the threshold does not flicker the alarm and flood the dashboard
  static bool areKeysOnPad = false;
  static unsigned long differsSince = 0;
  int requiredLevel = areKeysOnPad ? activeThreshold - HYSTERESIS : activeThreshold;
  bool reading = (currentFSR >= requiredLevel);
  if (reading == areKeysOnPad) {
    differsSince = 0;
  } else if (differsSince == 0) {
    differsSince = millis();
  } else if (millis() - differsSince >= KEYS_SETTLE_MS) {
    areKeysOnPad = reading;
    differsSince = 0;
  }

  // 3. Evaluate Logic: Door Open AND Keys on Tray
  bool forgotKeysAlert = (isDoorOpen && areKeysOnPad);

  // 4. Update Alarm Outputs
  if (forgotKeysAlert) {
    digitalWrite(PIN_LED, HIGH);
    updateAlarmBuzzer(); // Non-blocking standard pulsing alarm
  } else {
    digitalWrite(PIN_LED, LOW);
    if (previousAlarm) silenceAlarmBuzzer();
  }

  // Send a record on every change and on each heartbeat (the net task does the rest)
  bool alarmStarted = forgotKeysAlert && !previousAlarm;
  bool changed = isDoorOpen != previousDoor || areKeysOnPad != previousKeys ||
                 forgotKeysAlert != previousAlarm;
  if (firstSample || changed || pushRequested || currentMillis - lastHeartbeat >= heartbeatInterval) {
    Sample sample = {};
    sample.event = alarmStarted ? EV_ALARM : firstSample ? EV_BOOT : changed ? EV_CHANGE
                 : pushRequested ? EV_MANUAL : EV_HEARTBEAT;
    sample.seq = nextSeq++;
    sample.upMs = currentMillis;
    sample.epoch = epochNow();
    sample.door = isDoorOpen;
    sample.keys = areKeysOnPad;
    sample.alarm = forgotKeysAlert;
    sample.adc = currentFSR;
    sample.mv = lastMv;
    sample.grams = estimateGrams(lastMv);
    queueSample(sample);
    lastHeartbeat = currentMillis;
    firstSample = false;
    if (pushRequested) Serial.println("[PUSH] Reading queued for the dashboard");
    pushRequested = false;
  }
  previousDoor = isDoorOpen;
  previousKeys = areKeysOnPad;
  previousAlarm = forgotKeysAlert;

  // Last-resort recovery if the network task ever gets stuck
  if (millis() - netAliveMs > 300000UL) ESP.restart();

  // 5. Serial status: on every change and every 5 s (every 0.5 s in "live" mode)
  if (!serialQuiet && (changed || currentMillis - lastSerialPrint >= (liveOutput ? telemetryInterval : statusInterval))) {
    lastSerialPrint = currentMillis;
    if (forgotKeysAlert) {
      Serial.printf("[ALARM] Door: OPEN | Tray: PRESENT | ADC: %4d (>= %d) | Buzzer: ACTIVE\n",
                    currentFSR, activeThreshold);
    } else {
      Serial.printf("[STATUS] Door: %-6s | Tray: %-7s | ADC: %4d | Thresh: %3d | State: OK\n",
                    isDoorOpen ? "OPEN" : "CLOSED",
                    areKeysOnPad ? "PRESENT" : "EMPTY",
                    currentFSR,
                    activeThreshold);
    }
  }

  // 6. OLED refresh
  if (currentMillis - lastTelemetryTime >= telemetryInterval) {
    lastTelemetryTime = currentMillis;
    updateOLED(isDoorOpen, areKeysOnPad, forgotKeysAlert, currentFSR, activeThreshold);
  }
}
