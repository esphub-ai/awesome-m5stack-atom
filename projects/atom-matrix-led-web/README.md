# Atom Matrix LED Web

Light effects for the 5x5 RGB matrix of the M5Stack Atom-Matrix (`m5stack/atom-matrix`, ESP32-PICO-D4, 4 MB flash, no PSRAM). Change them with the button under the matrix, from a web page on the LAN or through the EspHub tunnel, or from EspHub.

## Button

The button sits under the matrix: press the matrix.

| Action | Result |
|---|---|
| Click | Next effect: Rainbow, Breathe, Solid, Blink, Ripple, Sparkle, Heart, Off |
| Double-click | Scroll the IP address across the matrix ("NO WIFI" while offline) |
| Hold for 0.7 s | Next palette color. Rainbow and Off switch to Solid so the color shows. |

A click takes effect 0.3 s after release, when no second click follows. The address also scrolls once after the first Wi-Fi connection after boot. Settings are saved 2 s after the last change and restored at boot. Holding the matrix while powering on starts the EspHub Bootloader instead.

## Brightness

M5Stack warns that a bright, fully lit matrix overheats the LEDs and the acrylic cover. Its M5Atom library maps brightness 0..100 to a FastLED level of 0..40 of 255, and so does this app: 100 % is level 40, the default 50 % is level 20, the value M5Stack recommends.

## Web page

- LAN: `http://<device-ip>/`. Double-click the matrix to read the address.
- Anywhere: `https://<device-slug>.esphub.sh` through the EspHub tunnel, signed in with the EspHub account that owns the device. The Atom-Matrix has no PSRAM, so the tunnel reserves about 47 KiB of internal RAM at boot.

The page shows a live preview of the matrix, polls the device every 2 s so button presses show up, and has a button that scrolls the IP address on the matrix.

### API

| Method | Path | Body | Response |
|---|---|---|---|
| `GET` | `/api/state` | | Status JSON |
| `POST` | `/api/state` | `{"effect":"heart","color":"#ff0000","brightness":50}` or `{"next":"effect"}` / `{"next":"color"}`. Absent fields are kept. | Status JSON, or `400` with `{"ok":false,"error":...}` |
| `POST` | `/api/show-ip` | | Status JSON; the matrix scrolls the IP address |

Status JSON: `{"board":"Atom Matrix","effect":"heart","effects":[...],"palette":[...],"color":"#ff0000","brightness":50,"ip":"192.168.1.42","hub":true}`.

## EspHub

- `devices_send` payloads: `"status"`, `"next"`, `"ip"`, or the same object as `POST /api/state`. A message with an ID gets the status JSON as its reply.
- Console command: `led [status|next|ip|effect <name>|color <#rrggbb|next>|brightness <0..100>]`.
- Every change is logged with `ESP_LOGI` and sent as an `led_state` event with its source (`button`, `web`, `esphub` or `command`).

## Hardware

| Part | GPIO | Notes |
|---|---|---|
| 25 WS2812C-2020 LEDs | 27 | GRB, pixel (x, y) is index x + 5y as in the M5Atom library's `drawpix(x, y)`. Driven by the SPI peripheral with DMA, because the ESP32's RMT has no DMA and Wi-Fi interrupts could garble its timing. |
| Button | 39 | Active low with the board's pull-up |

Sources: the PinMap on the [Atom-Matrix documentation page](https://docs.m5stack.com/en/core/ATOM%20Matrix) and the M5Atom library ([m5stack/M5Atom](https://github.com/m5stack/M5Atom/tree/5a9faefcdfaff7f01f84914f23f4f252fd321a00), MIT): `src/utility/LED_DisPlay.h` (`DATA_PIN 27`, `NUM_LEDS 25`, brightness mapping in `LED_DisPlay.cpp`) and `src/M5Atom.h` (`Button(39, ...)`). No M5Stack code is copied.

The IR LED (GPIO 12) and the MPU6886 IMU are not used.
