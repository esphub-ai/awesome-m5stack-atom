# awesome-m5stack-atom

EspHub projects and firmware examples for the **M5Stack Atom** series (`atom-echo`, `atom-lite`, `atom-matrix`, `atom-psram`, `atom-voices3r`, `atoms3`, `atoms3-lite`, `atoms3r`, `atoms3r-cam`, `atoms3r-ext`, `atoms3u`).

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
| `atoms3r-cam-factory-demo` | AtomS3R-CAM Factory User Demo | `m5stack/atoms3r-cam` | `d6023bfc-3d91-452a-ba29-952413297b7b` |
| `atoms3r-cam-stream` | AtomS3R-CAM HTTP MJPEG Stream | `m5stack/atoms3r-cam` | `b0e66078-0288-4ba7-90a0-904ddbb471fb` |
| `openai-realtime` | OpenAI Realtime Voice Client | `m5stack/atoms3` | `a0737ab7-f2f3-4145-9b36-606d414dbe57` |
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
