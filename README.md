# Smart Railway Station Announcement System

A low-cost IoT prototype that announces **which specific train** is arriving, **only when it is physically there**. Built with a NodeMCU ESP8266, an RC522 RFID reader and an IR sensor. Any phone or laptop acts as the station PA system using the browser's built-in text-to-speech.

> Embedded System project, by **Charindu Munasinghe**

---

## The Problem

In Sri Lanka, many railway stations rely on manual announcements, and small rural stations often have none. Announcements played too early cause passengers to rush or crowd the platform edge. Passengers also cannot tell **which** train is arriving, where it is going, or whether it is an express or slow service.

## The Solution: Two-Factor Sensor Fusion

An IR sensor alone cannot tell *what* passed (a hand, a bird or a train), and an RFID reader alone cannot confirm the train is *physically* at the platform. This system requires **both**:

| Factor | Sensor | Answers |
|---|---|---|
| Identity | RC522 RFID reader | *Which* train is this? |
| Presence | FC-51 IR sensor | Is it *physically* here? |

The announcement fires only when both agree. An IR trigger with no tag is ignored, and an unregistered tag is rejected.

---

## Features

- Unique train identification through RFID UIDs
- Two-factor verification (RFID, then IR confirmation within a time window)
- Dynamic text-to-speech through the Web Speech API (no MP3 module, SD card or speaker)
- Live web dashboard served directly from the ESP8266
- Six-state Finite State Machine with non-blocking `millis()` timing
- LED platform signals (green, red, blue)
- Live event log and counters (trains today, unknown tags, rejected triggers)
- Voice and speed selection in the dashboard

---

## Components

| Component | Purpose |
|---|---|
| NodeMCU ESP8266 | Main controller, Wi-Fi and web server |
| RC522 RFID reader (13.56 MHz) + tags | Train identification |
| FC-51 IR obstacle sensor | Physical presence confirmation |
| Green, Red, Blue LEDs | Platform status signals |
| 220 Ω resistors (x3) | LED protection |
| 2 breadboards + jumper wires | Signal pillar and station wiring |
| Micro-USB cable / power bank | Power |
| Phone or laptop | Dashboard and announcement speaker |

---

## Wiring

![Circuit diagram]([docs/circuit-diagram.png](https://drive.google.com/file/d/13MK9N9FXvzTrm2jpZnqxcXl7ddXv8wj0/view?usp=drive_link))

| Component | Pin | NodeMCU Pin | Notes |
|---|---|---|---|
| RC522 | SDA (SS) | D8 (GPIO15) | SPI slave select |
| RC522 | SCK | D5 (GPIO14) | SPI clock |
| RC522 | MOSI | D7 (GPIO13) | SPI data out |
| RC522 | MISO | D6 (GPIO12) | SPI data in |
| RC522 | RST | Not connected | Software reset (`UINT8_MAX`) |
| RC522 | 3.3V / GND | 3V3 / GND | **Never connect to 5V** |
| FC-51 IR | OUT | D3 (GPIO0) | LOW = object detected |
| FC-51 IR | VCC / GND | 3V3 / GND | |
| Green LED (+) | via resistor | D0 (GPIO16) | Platform clear |
| Red LED (+) | via resistor | D1 (GPIO5) | Warning / movement |
| Blue LED (+) | via resistor | D2 (GPIO4) | Train at platform |
| All LED (-) | | GND | Common ground |

> **GPIO0 (D3) note:** this pin must be HIGH at boot. If uploads fail with `Timed out waiting for packet header`, disconnect the IR sensor's OUT wire while uploading.

---

## How It Works (State Machine)

```
IDLE ──(valid RFID tag)──► TAG_READ ──(IR confirms)──► ARRIVING
  ▲                            │                           │
  │                    (5 s timeout,                       ▼
  │                   announcement cancelled)         AT_STATION
  │                            │                           │
  │                            ▼                           ▼
  └──────────────────────── COOLDOWN ◄────────────── DEPARTING
```

| State | LED | What happens |
|---|---|---|
| IDLE | 🟢 Green | Waiting for a tag. IR triggers with no tag are logged as false alarms. |
| TAG_READ | 🔴 Flashing | Tag matched in the database; waits up to 5 s for the IR sensor. |
| ARRIVING | 🔴 Flashing | Arrival announcement spoken. |
| AT_STATION | 🔵 Steady | Train parked; waits for the dwell time. |
| DEPARTING | 🔴 Flashing | Departure announcement spoken. |
| COOLDOWN | 🟢 Green | Brief lockout, then back to IDLE. |

---

## Getting Started

### 1. Install
- [Arduino IDE](https://www.arduino.cc/en/software)
- ESP8266 board package (Boards Manager: *esp8266 by ESP8266 Community*)
- `MFRC522` library (Library Manager)

### 2. Find your tag UIDs
Upload a simple RFID reader sketch, open the Serial Monitor at **115200 baud**, and scan each tag to read its UID (e.g. `A3 7E 13 3A`).

### 3. Register your trains
Edit `trainDatabase[]` in the code:

```cpp
Train trainDatabase[] = {
  {"A3 7E 13 3A", "Udarata Menike", "1005", "Colombo Fort", "Badulla", 1, "Express"},
  {"41 6F EC 6E", "Ruhunu Kumari",  "8058", "Maradana",     "Matara",  2, "Express"}
};
```

### 4. Choose a Wi-Fi mode
```cpp
#define USE_ACCESS_POINT_MODE  true   // true: ESP creates its own hotspot
                                      // false: joins your existing Wi-Fi
```
Set your own Wi-Fi name and password in `STA_SSID` and `STA_PASS` if using station mode. **Never commit real credentials.**

### 5. Upload
Select **NodeMCU 1.0 (ESP-12E Module)**, choose the COM port and click **Upload**.

### 6. Open the dashboard
- Hotspot mode: connect to `RailwayStation` (password in the code), then open **http://192.168.4.1**
- Station mode: open the IP address printed in the Serial Monitor
- Tap **TAP TO ENABLE ANNOUNCEMENTS** once (browsers block auto-playing audio)

---

## Test Results

| # | Scenario | Result |
|---|---|---|
| 1 | Unregistered RFID tag | ✅ Rejected, logged, no announcement |
| 2 | Hand waved at IR sensor (no tag) | ✅ Ignored as a false alarm |
| 3 | Valid tag but IR never triggered | ✅ Times out after 5 s, announcement cancelled |
| 4 | Valid tag, then IR within 5 s | ✅ Announcement plays, LEDs cycle correctly |
| 5 | Phone on the ESP's offline hotspot | ✅ Works using offline device voices |

---

## Challenges and Lessons

- **USB driver:** the board used an FTDI FT232R chip, not CH340 or CP2102.
- **Boot pins:** GPIO0 (D3) can block code uploads, so the RFID reset was moved to software.
- **RFID frequency:** 125 kHz key tags are incompatible with the 13.56 MHz RC522; only 13.56 MHz tags work.
- **False triggers:** an IR sensor alone fires on any object, which led to the RFID plus IR fusion design.
- **Browser audio policy:** autoplay is blocked, so a "tap to enable" button was added.
- **Offline voices:** cloud voices need internet, so a voice selector was added for offline voices.

---

## Future Improvements

- Sinhala and Tamil announcements
- Live timetable and delay detection
- Multi-platform support
- WhatsApp or SMS alerts for the station master
- Cloud train database and a passenger tracking app
- Automated railway gate integration
- Solar and battery backup for rural stations

---

## Repository Structure

```
smart-railway-station-announcement/
├── SmartRailwayStation.ino
├── README.md
└── docs/
    ├── circuit-diagram.png
    ├── prototype.jpg
    └── report.pdf
```

---

## Author

**Charindu Munasinghe**
🔗 LinkedIn: `<your profile link>`

## 📄 License

MIT License. Free to use, modify and learn from.
