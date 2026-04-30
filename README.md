# Two-Factor Lock System — Seeed XIAO ESP32S3 Sense

An embedded two-factor authentication lock system built on the Seeed XIAO ESP32S3 Sense. Access requires both a 4-digit PIN entered via IR remote and a spoken colour word verified by an on-device machine learning model.

## How it works

**Factor 1 — PIN entry**
The user enters a 4-digit code using an IR remote. The code is compared against one stored on a microSD card (`lock_config.txt`).

**Factor 2 — Voice colour challenge**
If the PIN is correct, a random number (1–7) is displayed. The user looks up the corresponding colour from a numbered vocabulary list and speaks it aloud. The onboard PDM microphone captures the audio and runs it through an Edge Impulse keyword classifier. Up to 4 attempts are given (4 seconds total). A confidence score ≥ 80% is required for a match.

If both factors pass, the system outputs `=== UNLOCKED ===`.

## Hardware

| Component | Details |
|-----------|---------|
| MCU | Seeed XIAO ESP32S3 Sense |
| Microphone | MSM261D3526H1CPM (onboard PDM, GPIO 42/41) |
| IR receiver | Connected to A0 |
| MicroSD card | Connected via SPI, CS on GPIO 21 |

## Colour vocabulary

| Number | Colour |
|--------|--------|
| 1 | Blue |
| 2 | Cyan |
| 3 | Green |
| 4 | Magenta |
| 5 | Red |
| 6 | White |
| 7 | Yellow |

## Pin mapping

| Signal | GPIO |
|--------|------|
| SD CS | 21 |
| IR Receiver | A0 |
| PDM CLK | 42 |
| PDM DATA | 41 |

## IR remote hex codes

| Digit | Hex |
|-------|-----|
| 0 | 0x16 |
| 1 | 0x0C |
| 2 | 0x18 |
| 3 | 0x5E |
| 4 | 0x08 |
| 5 | 0x1C |
| 6 | 0x5A |
| 7 | 0x42 |
| 8 | 0x52 |
| 9 | 0x4A |

## Dependencies

- [SdFat - Adafruit Fork](https://github.com/adafruit/SdFat)
- [IRremote](https://github.com/Arduino-IRremote/Arduino-IRremote) ^4.7.1
- [ESP_I2S](https://github.com/espressif/arduino-esp32) (bundled with ESP32 Arduino core)
- Edge Impulse exported library (`lib/model/`) — keyword classifier trained on colour words

## Build & flash

Built with [PlatformIO](https://platformio.org/).

```bash
pio run --target upload
pio device monitor
```

Open the Serial Monitor **after** the board has fully booted (native USB — no UART bridge chip).

## Configuration

The PIN is stored in `lock_config.txt` on the SD card in the format `CODE:1234`. It is written on first boot. To change the PIN, modify the `writeToSD` call in `setup()`.
