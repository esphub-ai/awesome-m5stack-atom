# awesome-m5stack-atom

EspHub projects and firmware examples for the **M5Stack Atom** series (`atom-psram`, `atom-voices3r`, `atoms3`, `atoms3-lite`, `atoms3r`, `atoms3r-cam`, `atoms3r-ext`, `atoms3u`).

## Supported Boards

| Board ID | SoC | Flash | PSRAM | `m5_board_id` |
|---|---|---|---|---|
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
| `atoms3r-cam-stream` | AtomS3R-CAM HTTP MJPEG Stream | `m5stack/atoms3r-cam` | `b0e66078-0288-4ba7-90a0-904ddbb471fb` |
| `openai-realtime` | OpenAI Realtime Voice Client | `m5stack/atoms3` | `6d7cc7c1-f071-4aaa-aeee-7f07ae130bf9` |
| `xiaozhi` | Xiaozhi AI Voice Assistant for Atom | `m5stack/atoms3`, `m5stack/atoms3r`, `m5stack/atom-voices3r` | `9bf64bd5-cfde-43cf-bde3-e39aeee7180b` |

## Local Validation & Build

```bash
npm run validate
npm test
python3 scripts/build.py --all --out dist
```
