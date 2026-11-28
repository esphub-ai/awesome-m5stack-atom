# awesome-m5stack-atom

EspHub projects and firmware examples for the **M5Stack Atom** series (`atom-psram`, `atom-voices3r`, `atoms3`, `atoms3-lite`, `atoms3r`, `atoms3r-cam`, `atoms3r-ext`, `atoms3u`).

## Supported Boards

| Board ID | SoC | Flash | PSRAM | `m5_board_id` |
|---|---|---|---|---|
| `m5stack/atom-psram` | `esp32` | 8 MB (Quad) | — | `129` |
| `m5stack/atom-voices3r` | `esp32s3` | 8 MB (Quad) | — | `145` |
| `m5stack/atoms3` | `esp32s3` | 8 MB (Quad) | — | `11` |
| `m5stack/atoms3-lite` | `esp32s3` | 8 MB (Quad) | — | `137` |
| `m5stack/atoms3r` | `esp32s3` | 8 MB (Quad) | — | `18` |
| `m5stack/atoms3r-cam` | `esp32s3` | 8 MB (Quad) | Octal | — |
| `m5stack/atoms3r-ext` | `esp32s3` | 8 MB (Quad) | — | `143` |
| `m5stack/atoms3u` | `esp32s3` | 8 MB (Quad) | — | `138` |

## Projects

| Slug | Name | Boards | EspHub Project ID |
|---|---|---|---|
| `atom-psram-counter` | Atom-PSRAM Counter | `m5stack/atom-psram` | `33e8ef01-1dbc-46e2-a5b0-c8b15f5e0206` |
| `atom-psram-i2c-tester` | Atom-PSRAM I2C Tester | `m5stack/atom-psram` | `97c18121-e1c6-4fe5-89fc-e9df671d3611` |
| `atom-psram-storage-notes` | Atom-PSRAM Storage Notes | `m5stack/atom-psram` | `3cec974e-4620-4a1c-9d59-42127932a7b2` |
| `buttons` | Atom-PSRAM Buttons | `m5stack/atom-psram` | `f796eb67-a9e8-40bf-849b-7a782a7ae097` |

## Local Validation & Build

```bash
npm run validate
npm test
python3 scripts/build.py --all --out dist
```
