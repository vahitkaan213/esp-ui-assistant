# ESP UI — AI Voice Assistant on an ESP32-S3 Display

A desk companion built on a 4.3" ESP32-S3 touchscreen (GUITION JC4827W543, 480×272, NV3041A QSPI).
It started as a pixel-clock dashboard and grew into a talking AI assistant with an animated character face.

![Dashboard pages captured from the device](docs/screenshots/overview.png)

*Real frames read from the board's framebuffer over USB serial: clock, system monitor, Claude Code usage, GitHub activity, macro deck and sound settings. The UI is a hard-coded "Arch terminal" theme with a tmux-style tab bar.*

## What's inside

| Folder | What it is |
|---|---|
| `dashboard-firmware/` | PlatformIO firmware for the dashboard: NTP clock, now-playing and lyric pages, tasks board, system info, USB HID macro deck, battery monitor, Wi-Fi OTA updates. Includes the Python **bridge** (`bridge/server.py`) that feeds the board over USB serial / Wi-Fi (media via MPRIS, phone notifications via KDE Connect, system stats). |
| `assistant/firmware/` | Assistant firmware: portrait 272×480 face, idle breathing and blinking, 10 facial expressions, sprite alpha compositing from PSRAM at 21–30 fps, subtitles, audio streaming to the on-board speaker. |
| `assistant/pc/` | The "brain" on the PC: microphone → energy-based voice activity detection → faster-whisper speech-to-text → Claude Agent SDK → Chatterbox TTS on an AMD GPU (ROCm) → speaker. Touch the screen to talk or to interrupt. |

## Highlights

- ~0.5 s to the first LLM token with short answers; STT ~0.4 s (base.en, CPU int8).
- The 3D VRM character is rendered to sprites in headless Chromium (three-vrm) and uploaded to the SD card over USB.
- Two-frame body blending + face patch compositing keeps animation smooth on an MCU.

## Build

```bash
cd dashboard-firmware            # or assistant/firmware
cp include/secrets.example.h include/secrets.h          # Wi-Fi + OTA password
cp include/bridge_config.example.h include/bridge_config.h   # bridge token + PC address
pio run -t upload
```

Set `upload_port` in `platformio.ini` to your board's serial device.

## Security notes

- The bridge listens on the LAN (port 8765). Every API call needs a random bearer token; a phone/browser gets it once with a 6-digit pairing code (rate-limited). Traffic is plain HTTP, so use it only on a trusted home network.
- The board's own HTTP routes (`/page`, `/wallpaper`, `/battery/cal`) require the same token; Wi-Fi firmware updates use an ArduinoOTA password. Both live in git-ignored headers.

## Not included

- Character art, animation frames and wallpapers (third-party artwork / non-redistributable licence). The generator scripts in `dashboard-firmware/tools/` show how they were produced.
- Display and touch libraries (`Arduino_GFX`, `TouchLib`) — install them into `dashboard-firmware/lib/`.

Note: some code comments are in Turkish.
