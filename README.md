# awesome-m5stack-atom

EspHub projects and firmware examples for the **M5Stack Atom** series (`atom-echo`, `atom-lite`, `atom-matrix`, `atom-psram`, `atom-voices3r`, `atoms3`, `atoms3-lite`, `atoms3r`, `atoms3r-cam`, `atoms3r-ext`, `atoms3u`).

## On EspHub

[EspHub](https://esphub.ai) gives coding agents such as Claude Code, Codex, and Cursor MCP tools to build, wirelessly OTA-flash, roll back, and remotely access ESP32 boards. The projects in this repository are published to the EspHub catalog and can be installed over the air.

- **Board pages:** [M5Stack Atom-Echo](https://esphub.ai/boards/m5stack/atom-echo) · [M5Stack Atom-Lite](https://esphub.ai/boards/m5stack/atom-lite) · [M5Stack Atom-Matrix](https://esphub.ai/boards/m5stack/atom-matrix) · [M5Stack Atom-PSRAM](https://esphub.ai/boards/m5stack/atom-psram) · [M5Stack Atom VoiceS3R](https://esphub.ai/boards/m5stack/atom-voices3r) · [M5Stack AtomS3](https://esphub.ai/boards/m5stack/atoms3) · [M5Stack AtomS3-Lite](https://esphub.ai/boards/m5stack/atoms3-lite) · [M5Stack AtomS3R](https://esphub.ai/boards/m5stack/atoms3r) · [M5Stack AtomS3R-CAM](https://esphub.ai/boards/m5stack/atoms3r-cam) · [M5Stack AtomS3R-Ext](https://esphub.ai/boards/m5stack/atoms3r-ext) · [M5Stack AtomS3U](https://esphub.ai/boards/m5stack/atoms3u)
- **Project pages:** [Atom Matrix LED Web](https://esphub.ai/projects/atom-matrix-led-web) · [Atom Neon Pinball](https://esphub.ai/projects/atom-neon-pinball) · [AtomS3R-CAM Factory User Demo](https://esphub.ai/projects/atoms3r-cam-factory-user-demo) · [AtomS3R-CAM HDMI Output](https://esphub.ai/projects/atoms3r-cam-hdmi-output) · [AtomS3R-CAM HTTP MJPEG Stream](https://esphub.ai/projects/atoms3r-cam-http-mjpeg-stream) · [OpenAI Realtime Voice Assistant](https://esphub.ai/projects/openai-realtime-voice-assistant) · [StackChan BLE Joystick Remote](https://esphub.ai/projects/stackchan-ble-joystick-remote) · [Xiaozhi AI Voice Assistant](https://esphub.ai/projects/xiaozhi-ai-voice-assistant)
- **Compare:** [ESP32-S3 boards with display](https://esphub.ai/boards/best/esp32-s3-display) · [ESP32 boards for voice & AI assistants](https://esphub.ai/boards/best/esp32-voice-ai) · [ESP32 camera boards](https://esphub.ai/boards/best/esp32-camera)
- **Browse:** [All M5Stack boards](https://esphub.ai/boards/m5stack) · [All ESP32 boards](https://esphub.ai/boards) · [All projects](https://esphub.ai/projects)

## Supported Boards

| Board ID | SoC | Flash | PSRAM | `m5_board_id` |
|---|---|---|---|---|
| `m5stack/atom-echo` | `esp32` | 4 MB (Quad) | — | `142` |
| `m5stack/atom-lite` | `esp32` | 4 MB (Quad) | — | `128` |
| `m5stack/atom-matrix` | `esp32` | 4 MB (Quad) | — | `141` |
| `m5stack/atom-psram` | `esp32` | 8 MB (Quad) | — | `129` |
| `m5stack/atom-voices3r` | `esp32s3` | 8 MB (Quad) | Octal | `145` |
| `m5stack/atoms3` | `esp32s3` | 8 MB (Quad) | — | `11` |
| `m5stack/atoms3-lite` | `esp32s3` | 8 MB (Quad) | — | `137` |
| `m5stack/atoms3r` | `esp32s3` | 8 MB (Quad) | Octal | `18` |
| `m5stack/atoms3r-cam` | `esp32s3` | 8 MB (Quad) | Octal | — |
| `m5stack/atoms3r-ext` | `esp32s3` | 8 MB (Quad) | — | `143` |
| `m5stack/atoms3u` | `esp32s3` | 8 MB (Quad) | — | `138` |

## Projects

| Slug | Name | Boards | EspHub Project ID |
|---|---|---|---|
| `atom-matrix-led-web` | Atom Matrix LED Web | `m5stack/atom-matrix` | `efeae235-802b-44e3-8ba7-4e05364f01f3` |
| `atom-pinball` | Atom Neon Pinball | `m5stack/atoms3`, `m5stack/atoms3r` | `f671ceb2-ec6c-4856-998a-8f0bb820e7b4` |
| `atoms3r-cam-factory-demo` | AtomS3R-CAM Factory User Demo | `m5stack/atoms3r-cam` | `d6023bfc-3d91-452a-ba29-952413297b7b` |
| `atoms3r-cam-hdmi` | AtomS3R-CAM HDMI Output | `m5stack/atoms3r-cam` | `fd55d865-2133-4908-8d66-538ddf75017d` |
| `atoms3r-cam-stream` | AtomS3R-CAM HTTP MJPEG Stream | `m5stack/atoms3r-cam` | `b0e66078-0288-4ba7-90a0-904ddbb471fb` |
| `openai-realtime` | OpenAI Realtime Voice Client | `m5stack/atoms3` | `a0737ab7-f2f3-4145-9b36-606d414dbe57` |
| `stackchan-ble-remote` | StackChan BLE Joystick Remote | `m5stack/atoms3r` | `5e6f6f3b-366a-4b30-97bd-f30014e4502c` |
| `xiaozhi` | Xiaozhi AI Voice Assistant for Atom | `m5stack/atoms3`, `m5stack/atoms3r`, `m5stack/atom-voices3r` | `a75642a4-3cf4-4cd9-aace-cf740ed79418` |

## Local Validation & Build

```bash
npm run validate
npm test
python3 scripts/build.py --all --out dist
```

## Return to EspHub Bootloader

Hold the listed button while powering on the board. Keep it pressed until the application samples it at startup.

| Board | Button |
|---|---|
| `m5stack/atom-echo` | BtnA (front button, GPIO 39) |
| `m5stack/atom-lite` | BtnA (front button, GPIO 39) |
| `m5stack/atom-matrix` | BtnA (front button, GPIO 39) |
| `m5stack/atoms3` | BtnA (press the screen) |

For an in-app **Return to EspHub Bootloader** action, include `eh_agent.h` and call `eh_enter_bootloader()` after `eh_agent_start()` succeeds. The device restarts on success. If the call returns an error, report it in the application.
