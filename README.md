# Two-Factor Lock System — Seeed XIAO ESP32S3 Sense

An embedded two-factor authentication lock system built on the Seeed XIAO ESP32S3 Sense and the Seeed XIAO Expansion Board. Access requires both a 4-digit PIN entered via IR remote and a spoken colour word verified by an on-device Edge Impulse keyword classifier.

This implementation includes the **CSC530** extensions: SD-card logging with RTC timestamps, OLED state feedback, and audible buzzer feedback.

## Group Members

| Name                      | Contribution                                                               |
| ------------------------- | -------------------------------------------------------------------------- |
| Moses Onsare              | System architecture, IR input, SD card, Edge Impulse inference integration |
| Moinuddin Mohammed Faraaz | Edge Impulse Model Training                                                |
| Bhupathiraju Koushik      | SD Card Logging, UI Feedback, Buzzer Integration                           |

## How it works

**Factor 1 — PIN entry**
The user enters a 4-digit code using the XIAO IR remote. The code is compared against one stored on a microSD card (`lock_config.txt`).

**Factor 2 — Voice colour challenge**
On a correct PIN, a random number 1–7 is shown on the OLED. The user looks up the matching colour from the vocabulary list and speaks it aloud. The onboard PDM microphone captures the audio and runs it through an Edge Impulse keyword classifier. Up to 4 attempts are given (≈ 4 seconds total). A confidence score ≥ 80% is required for a match.

If both factors pass, the OLED shows `UNLOCKED`. Any failure shows `ACCESS DENIED` and the system returns to the LOCKED state.

## States

| State         | Display                               | Notes                    |
| ------------- | ------------------------------------- | ------------------------ |
| LOCKED        | `LOCK` (large) + "Enter 4-digit code" | Idle, waiting for IR     |
| CODE ENTRY    | live digit field `1 2 _ _`            | One tick beep per digit  |
| VOICE ENTRY   | `Speak #N` + attempt counter          | Attempts shown 1/4 → 4/4 |
| UNLOCKED      | `UNLOCKED`                            | Two-tone success beep    |
| ACCESS DENIED | `ACCESS DENIED`                       | Two-tone fail beep       |

A failed voice attempt returns to **LOCKED** (documented per spec — failed voice attempts may return to LOCKED or CODE ENTRY).

## Hardware

| Component   | Details                                             |
| ----------- | --------------------------------------------------- |
| MCU         | Seeed XIAO ESP32S3 Sense                            |
| Microphone  | MSM261D3526H1CPM (onboard PDM, GPIO 42/41)          |
| IR receiver | Grove on A0                                         |
| MicroSD     | XIAO Sense onboard SD slot, CS on GPIO 21           |
| OLED        | SSD1306 128×64, I2C @ 0x3C (on the expansion board) |
| RTC         | PCF8563 I2C @ 0x51 (on the expansion board)         |
| Buzzer      | Passive on D3 / GPIO 4 (on the expansion board)     |

## Colour vocabulary

| Number | Colour  |
| ------ | ------- |
| 1      | Blue    |
| 2      | Cyan    |
| 3      | Green   |
| 4      | Magenta |
| 5      | Red     |
| 6      | White   |
| 7      | Yellow  |

## Pin mapping

| Signal               | GPIO        |
| -------------------- | ----------- |
| SD CS                | 21          |
| IR Receiver          | A0 (GPIO 1) |
| PDM CLK              | 42          |
| PDM DATA             | 41          |
| I2C SDA (OLED + RTC) | 5           |
| I2C SCL (OLED + RTC) | 6           |
| Buzzer               | D3 (GPIO 4) |

## IR remote hex codes

| Digit | Hex  |
| ----- | ---- |
| 0     | 0x16 |
| 1     | 0x0C |
| 2     | 0x18 |
| 3     | 0x5E |
| 4     | 0x08 |
| 5     | 0x1C |
| 6     | 0x5A |
| 7     | 0x42 |
| 8     | 0x52 |
| 9     | 0x4A |

## SD-card files

`lock_config.txt` — written on first boot in the form

```
CODE:1234
```

The 4-digit PIN is read from this file on every unlock attempt.

`unlock_log.txt` — cleared on every boot. Each authentication attempt appends one line:

```
YY:MM:DD:HH:MM:SS,STAGE,RESULT,DETAIL
```

- `STAGE` — `CODE` or `VOICE`
- `RESULT` — `PASS` or `FAIL`
- `DETAIL` — entered digits (CODE) or `<label> <confidence>` (VOICE)

Timestamps come from the PCF8563 RTC. On first boot the RTC is set from the build time. If the RTC is missing, the log uses uptime as `00:00:00:HH:MM:SS`.

## Dependencies

- [SdFat - Adafruit Fork](https://github.com/adafruit/SdFat)
- [IRremote](https://github.com/Arduino-IRremote/Arduino-IRremote) ^4.7.1
- [Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306)
- [Adafruit GFX Library](https://github.com/adafruit/Adafruit-GFX-Library)
- [Adafruit RTClib](https://github.com/adafruit/RTClib)
- [ESP_I2S](https://github.com/espressif/arduino-esp32) (bundled with ESP32 Arduino core)
- Edge Impulse exported library (`lib/model/`) — keyword classifier trained on the colour vocabulary

## Build & flash

Built with [PlatformIO](https://platformio.org/).

```bash
pio run --target upload
pio device monitor
```

The native USB port acts as both programmer and Serial monitor — open the monitor after the board has fully booted.

## Configuration

To change the PIN, edit the `writeToSD(CFG_FILE, "CODE:1234")` call in `setup()` (or modify `lock_config.txt` on the SD card directly).
