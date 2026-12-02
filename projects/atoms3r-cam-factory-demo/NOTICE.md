# Third-Party Notices

This project is an EspHub port that fetches and builds upstream source code at build time:

- **Upstream repository:** https://github.com/m5stack/AtomS3R-CAM-UserDemo
- **Pinned commit:** `be215f1d8458dec0a4ee9bb210104c8fdd8c8dc5` (branch `AtomS3R-CAM`)
- **Paths used:** `main/`, `asset_pool_gen/output/AssetPool.bin`
- **Repository license file:** None present at repository root.

Original copyright and license notices preserved in upstream source files:

- `main/` (`usb_webcam_main.cpp`, `service/*`, `utils/assets/*`, `utils/camera/*`, `utils/ir_nec_transceiver/*`, `utils/shared/*`, `utils/bmi270/*`):
  `SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD` — `SPDX-License-Identifier: MIT`
- `main/utils/bmi270/src/bmi270.h` (contains header notice derived from `Arduino_LSM9DS1`):
  `Copyright (c) 2019 Arduino SA. All rights reserved.` — GNU Lesser General Public License v2.1 or later (LGPL-2.1-or-later)
- `Forairaaaaa/mooncake` (pinned commit `52ce99196438ba03706cbb6aca33049520ccba3e`, tag `v1.2`):
  MIT License (includes bundled `spdlog` under MIT License)
- Managed ESP-IDF components (`espressif/usb_device_uvc`, `espressif/esp32-camera`, `espressif/arduino-esp32`, `esp32async/asynctcp`, `esp32async/espasyncwebserver`, `bblanchon/arduinojson`, `m5stack/m5unified`, `m5stack/m5gfx`):
  Retain their respective upstream open-source licenses.
