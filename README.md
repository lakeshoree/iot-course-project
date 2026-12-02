# UhOhMyKeys - IoT Smart Key Reminder System

**Course:** UCI ICS 147 (Internet of Things)  
**Hardware:** ESP32 DevKit V1, force-sensitive resistor (FSR), potentiometer, magnetic reed switch, 7-pin SPI OLED (SSD1306), buzzer

---

## 1. What it does

A key tray by the front door holds a pressure pad (FSR). A reed switch on the door detects when it opens. If the door opens **while keys are still on the tray**, the device:

* sounds a pulsing buzzer and turns on the LED,
* shows an alarm on the OLED,
* sends a **phone notification** (ntfy),
* and records the event on an **Adafruit IO dashboard** with live and historical values.

**Core logic:** `door open AND keys on tray  =>  alarm`

Why not a phone app? The sensing has to happen at the door and the tray, whether or not anyone has their phone with them.

---

## 2. Architecture

```
 FSR pad ──┐                                   ┌──> Adafruit IO ──> dashboard (live + history)
 Reed door ┼─> ESP32 ── Wi-Fi (HTTPS, verified) ┤
           │   │  core 1: sense + decide        └──> ntfy.sh ──────> phone notification
 OLED, buzzer, LED <─┘  core 0: network task
                          └─ flash buffer when offline
```

* **Core 1 (`loop()`)** reads sensors, decides the alarm and drives the buzzer, LED and OLED.
* **Core 0 (network task, `net.h`)** handles Wi-Fi, uploads, the phone alert and the offline buffer. A queue connects the two, so slow networking never delays the alarm.

---

## 3. Hardware and wiring

### OLED (7-pin SPI, in board order)

| OLED pin | ESP32 pin |
| :--- | :--- |
| GND | GND |
| VDD | 3V3 |
| SCK | D18 (GPIO 18) |
| SDA | D23 (GPIO 23) |
| RES | TX2 (GPIO 17) |
| DC | RX2 (GPIO 16) |
| CS | D5 (GPIO 5) |

### Sensors and outputs

| Component | Connection |
| :--- | :--- |
| **Buzzer** | + to GPIO 27, - to GND |
| **FSR pad** | One lead to **3V3**, the other to the **D34 (GPIO 34)** row |
| **Potentiometer** (voltage-divider resistor) | **Middle pin to GND**, one outer pin to the **D34 row**, other outer pin unconnected |
| **Reed switch** | One wire to **D4 (GPIO 4)**, the other to GND (closed = LOW, open = HIGH, internal pull-up) |
| **ATECC608A** (secure element, I2C) | 3V3, GND, **SDA to D21**, **SCL to D22** (I2C address 0x60) |
| **LED** | Built-in LED on GPIO 2 |
| **BOOT button** | Built-in, GPIO 0 |

**Potentiometer:** it forms a voltage divider with the FSR. A 10 kOhm pot turned fully to its **high** end (about 10 kOhm) worked well. Tape the knob so it cannot move, since turning it changes every reading. If you use a different fixed value, set `FSR_PULLDOWN_OHMS` in `main.cpp` to match.

**Mechanical setup:** the tray rests on a small firm bump (such as a rubber bumper) centered on the FSR circle and touches nothing else. Keeping keys in the same spot makes readings repeatable.

---

## 4. Setup

### 4.1 Adafruit IO (dashboard)

1. Create a free account at [io.adafruit.com](https://io.adafruit.com). The yellow key icon shows your username and key.
2. Create a feed **group named `uohmk`** containing five feeds named `grams`, `door`, `keys`, `alarm` and `log`.
3. Create a dashboard, for example with:
   * text blocks for `grams` (pad load now), `door` and `alarm`,
   * line charts for `grams`, `door` and `alarm` (history).

   On the free plan, uploads are limited to 30 data points per minute; the device respects this.

### 4.2 Phone notifications (ntfy)

Install the **ntfy** app, subscribe to a long random topic name of your choice and allow notifications. Anyone who knows the topic can read or send to it, so treat it like a password.

### 4.3 Firmware

This project uses **PlatformIO** (VS Code extension). Open the folder, then:

```
pio run -t upload
pio device monitor
```

The board needs a **2.4 GHz** network with a normal password. It cannot join WPA2-Enterprise networks or ones with a sign-in page.

### 4.4 Credentials

No credentials are in the source code or repository. Enter them once over serial, and they are stored in the board's flash (NVS). In the serial monitor, type:

```
PROVISION
```

The board pauses sensor output and asks for each value in turn: Wi-Fi name, Wi-Fi password (`-` for an open network), Adafruit IO username, Adafruit IO key and the ntfy topic. Each shows as you type, then turns into `*` after Enter. Press Enter on a prompt to keep its current value, or type `CANCEL` to stop.

Erasing the board's flash (`pio run -t erase`) or `CLEAR CREDS` removes them, so do this before handing the board to anyone else.

### 4.5 Calibration

Settings are saved in flash and survive reboots. The first boot tares automatically, so start with an **empty** tray.

1. With the tray empty, type `TARE` (or hold the **BOOT** button for 2 s).
2. Put a known weight on the tray, such as your keys weighed on a scale, and type `CAL <grams>` (for example `CAL 82`).

Weight in grams is **approximate**. FSRs drift, creep under constant load and respond to where the weight sits. Keys-present detection depends on the threshold below, not on the gram calibration.

---

## 5. Serial commands (type `HELP` to list them)

| Command | What it does |
| :--- | :--- |
| `HELP` | Shows the command list |
| `PUSH` | Sends a reading to the dashboard right now, without waiting for the next 30 s update |
| `PUBKEY` | Shows the ATECC608A public key and how many records were signed |
| `TARE` | Sets the empty level (tray must be empty) |
| `CAL <grams>` | Calibrates grams using a known weight on the tray |
| `LIVE` | Switches fast status output on or off |
| `PROVISION` | Enters the credentials |
| `CLEAR CREDS` | Erases all saved credentials |

Commands work in capitals or lowercase. Hold **BOOT** for 2 s for the same effect as `TARE`.

The terminal prints a `[STATUS]` line every 5 s and whenever something changes. `LIVE` prints one every 0.5 s, which helps while calibrating.

---

## 6. How the key detection works

* The threshold is the saved empty level plus `SENSITIVITY_OFFSET` (130 ADC counts).
* Once keys are detected, the reading must fall below the threshold minus `HYSTERESIS` (40) before the tray counts as empty, which stops flicker near the threshold.
* A change of state must hold for `KEYS_SETTLE_MS` (1.5 s) before it is accepted.
* The door switch is debounced for 50 ms.

Tune these constants at the top of `main.cpp` if your sensor setup differs.

---

## 7. Behavior while running unattended

The device sends a record to Adafruit IO on every state change and every 30 s.

| Situation | Behavior |
| :--- | :--- |
| Wi-Fi drops | Reconnects automatically; the local alarm keeps working |
| Adafruit IO unreachable or throttling | Records are saved to flash and replayed in order, with their original times |
| Reboot or power loss | Calibration, credentials and saved records persist; the record log notes the reset reason |
| Firmware hang | A loop watchdog reboots; a network task stuck for 5 min also restarts the board |
| Internet down during an alarm | The notification is retried every 10 s and marked as delayed (lost if the board reboots first) |

Uploads are limited to 5 records per minute. After an outage the dashboard catches up slowly (about 20 minutes per half hour offline); phone alerts are not delayed by this.

### Reliability test result

A 72-hour unattended run, Nov 28 12:27:52 am to Dec 1 12:27:52 am (PST):

| | Result |
| :--- | :--- |
| Records received | 8,794 of 8,794 |
| Restarts | 0 |
| Gaps over 100 s | None |
| Alarms recorded | 56 |
| Late uploads (over 60 s) | 207 (longest about 11.6 min); no gap was recorded, so these were held back before upload, most likely by the rate limit during bursts of changes |

---

## 8. Security

* Uploads and notifications use **HTTPS with certificate verification** (the root certificates are in `certs.h`); there are no skipped checks.
* Credentials are entered over serial and kept in NVS. They are not in the source or repository.
* The device accepts no network connections and has **no over-the-air update path**. Commands come only over the USB serial port.
* The Adafruit IO feeds are private.

**Known limits**

* NVS is not encrypted, so someone with physical access to the board could read the saved credentials. Flash encryption was deliberately not enabled.
* **Signed records:** if the ATECC608A is present and provisioned, each log record is signed with the chip's slot 0 key (ECDSA P-256 over SHA-256). The private key never leaves the chip. The signature is added to the log record as `sig`, and the boot record carries the public key. The code only reads the chip and asks it to sign; it never writes the configuration or locks anything. Without a provisioned chip, records are sent unsigned and the device keeps working.
* The Adafruit IO key on the board has full access to that account.
* Anyone who learns the ntfy topic can read or send notifications.
* Adafruit IO does not check the signatures, so verification is done afterwards on a computer. The public key is posted in the same channel as the data, so confirm it against the board's `PUBKEY` command.

---

## 9. Files

| File | Purpose |
| :--- | :--- |
| `main.cpp` | Main program: sensing, alarm decision, display, calibration and serial commands |
| `net.h` | Wi-Fi, uploads, offline buffer, phone notification and credential storage |
| `payload.h` | The record format sent to Adafruit IO, and the text that gets signed |
| `secure.h` | ATECC608A: reads the chip and signs each log record |
| `buzzer.h` | Buzzer chirp and alarm pattern |
| `certs.h` | Public root certificates used to verify Adafruit IO and ntfy |
| `platformio.ini` | Board, libraries and monitor settings |
