# ESP UI — AI Voice Assistant on an ESP32-S3 Display

A desk companion built on a 4.3" ESP32-S3 touchscreen (GUITION JC4827W543, 480×272, NV3041A QSPI).
It started as a pixel-clock dashboard and grew into a talking AI assistant with an animated character face.

![Dashboard pages captured from the device](docs/screenshots/overview.png)

*Real frames read from the board's framebuffer over USB serial: clock, system monitor, Claude Code usage, GitHub activity, macro deck and sound settings. The UI is a hard-coded "Arch terminal" theme with a tmux-style tab bar.*

## Dashboard pages

A tmux-style tab bar sits on top of every page; the BOOT button or the web panel switches pages. Everything works over USB or Wi-Fi.

| Page | What it shows / does |
|---|---|
| **Clock** | Big pixel clock synced over NTP (Warsaw DST rules), date, week number, weather, a year-progress bar and a night mode. |
| **Dashboard** | Clock and weather next to the to-do list, a Pomodoro timer and phone notifications from KDE Connect. |
| **Tasks** | Eisenhower board (urgent / important columns); tasks are added from the web panel, tapped to complete. |
| **Calendar** | Countdown to the next event, month view and agenda from any iCal feed (e.g. the university timetable), with 5-minute reminder cards. |
| **Now Playing** | Album art, title, artist and progress from the PC's media player (MPRIS), with play/pause/next controls. |
| **Lyric Art** | Kinetic, time-synced lyrics for the current song (LRCLIB), including Japanese titles. |
| **Claude** | Claude Code usage: tokens today, last 5 h, messages, model, an hourly output chart, an animated mascot and ESC / Shift-Tab / Enter keys. |
| **Git** | CI status of my repositories, pull requests waiting for review and a contribution heatmap from the GitHub API. |
| **Deck** | 12-key USB HID macro pad: media, volume, mic mute, screenshot, desktop, window overview, terminal and hold-to-lock. |
| **System** | CPU and GPU load, temperature, power and clocks, RAM, fan speed and network up/down rates. |
| **Cook** | Kitchen countdown with −1 m / +30 s / +1 m / +5 m / +10 m buttons; keeps running on other pages and rings with a notification card when it ends. |
| **Slideshow / Wallpaper** | Photos from the SD card; new wallpapers are uploaded from the web panel and duplicates are skipped. |
| **Sound / Brightness / Battery** | UI sounds and notification tones with night mute; screen brightness; Li-ion voltage, charge level and a 30-minute graph. |
| **Keyboard** | On-screen keyboard that types on the PC as a USB keyboard. |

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
