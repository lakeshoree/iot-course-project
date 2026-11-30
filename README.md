# UhOhMyKeys - IoT Smart Key Reminder System

**Course:** UCI ICS 147 (IoT / Embedded Systems)  
**Hardware:** ESP32, 20g–2kg Thin-Film Force Sensitive Resistor (FSR), Magnetic Door Switch, 7-Pin SPI OLED Display (SSD1306), Buzzer

---

## 1. System Overview

**UhOhMyKeys** monitors your front door and a key pad near the entrance. If you open the front door while your keys are still resting on the pad, it sounds an audible buzzer alarm, flashes an indicator LED, displays an alert on the OLED screen, and logs the event to the computer terminal.

### Core Logic
$$\text{Door Open (GPIO 4 = HIGH)} \quad\land\quad \text{Keys on Pad (GPIO 34 } \ge \text{Threshold)} \implies \mathbf{BUZZER\ ALARM\ \&\ ALERT!}$$

---

## 2. Complete Wiring Guide

### 7-Pin SPI OLED Display (Board Order)

| OLED Pin | ESP32 Pin / Silkscreen Label | Function |
| :--- | :--- | :--- |
| **GND** | **GND** | Ground |
| **VDD** | **3V3** | 3.3V Power Rail |
| **SCK** | **D18** (GPIO 18) | Hardware SPI Clock |
| **SDA** | **D23** (GPIO 23) | Hardware SPI MOSI (Data) |
| **RES** | **TX2** (GPIO 17) | Hardware Reset |
| **DC** | **RX2** (GPIO 16) | Data / Command selector |
| **CS** | **D5** (GPIO 5) | Chip Select |

---

### Sensors, Outputs & Resistors

| Component | Terminal / Wire | ESP32 Pin | Wiring Description |
| :--- | :--- | :--- | :--- |
| **Buzzer** | Positive (+) Pin | **GPIO 27** | Audible alarm pin |
| | Negative (-) Pin | **GND** | Ground |
| **FSR Pressure Pad** | Lead 1 | **3V3** | Power rail |
| | Lead 2 | **D34** (GPIO 34) | Analog input (ADC1) |
| **10kΩ Resistor** | Resistor | **D34 $\to$ GND** | Pull-down resistor for voltage divider |
| **Door Sensor (Reed Switch)** | Wire 1 | **D4** (GPIO 4) | Digital input with internal pull-up |
| | Wire 2 | **GND** | Closed = `LOW`, Open = `HIGH` |
| **Built-in LED** | Internal | **D2** (GPIO 2) | Flashes on alert |

---

## 3. Setup

The board uploads straight to Adafruit IO, so no computer needs to stay on.

1. **Secrets:** copy `secrets.example.h` to `secrets.h` and fill it in. `secrets.h` is git-ignored. The ESP32 needs a 2.4 GHz WPA2-Personal network (no WPA2-Enterprise or captive portal).
2. **Cloud:** run `python3 setup_adafruit.py` once. It creates the feeds and dashboard and prints the dashboard link.
3. **Phone:** install the **ntfy** app, subscribe to your `NTFY_TOPIC`, and allow notifications.
4. **Firmware:** `pio run -t upload`, then `pio device monitor`. In Arduino IDE, install the Adafruit SSD1306 and GFX libraries and select a partition scheme with SPIFFS and at least 1.3 MB for the app.
5. Move the board to any USB wall charger.

## 4. Calibration

Settings are saved in flash and survive reboots. The first boot tares automatically, so start with an empty pad.

* **Tare:** with the pad empty, hold the **BOOT** button for 2 s, or send `tare` over serial.
* **Grams:** place a known weight on the pad and send `cal <grams>` (for example `cal 150`).

Grams are approximate: FSRs drift, creep under constant load and depend on where the weight sits. Check several known weights and report the error.

## 5. Test

Put keys on the pad and open the door. The buzzer and LED start, the dashboard's alarm feed shows 1, and the phone gets a notification (at most one per minute).

## 6. How it behaves unattended

The board sends a record on every state change and every 30 s.

| Failure | Behaviour |
| :--- | :--- |
| Wi-Fi drop | Reconnects automatically; local alarm keeps working |
| Adafruit IO unreachable or throttling | Records are saved to flash and replayed in order with their original times |
| Reboot / power loss | Calibration and saved records persist; the log records the reset reason |
| Firmware hang | Loop watchdog reboots; a network task stuck for 5 min also restarts the board (the core 0 idle watchdog is off because TLS can exceed it) |
| Internet down during alarm | Notification is retried every 10 s and marked as delayed (lost if the board reboots first) |

Uploads are limited to 5 records per minute (free plan). After an outage the dashboard lags while it catches up, about 20 minutes for each half hour offline. Phone alerts are not delayed by this.

**Reliability report:** `python3 report.py` prints records received against expected, every gap and its cause, and saves `device_log.csv`. Adafruit IO's free plan does not keep data indefinitely, so run it soon after a test.

## 7. Security properties and limits

* Uploads and notifications use HTTPS with certificate verification; the feeds are private.
* The Adafruit IO key stored on the board gives full access to the account. Anyone with the board can read it from flash.
* Anyone who learns the ntfy topic name can read or post to it.
* Records are not signed individually, and the ATECC608A is not used.
* There is no remote command or over-the-air update path.
