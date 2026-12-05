// SPDX-License-Identifier: MIT
// M5Stack Atom-Matrix (ESP32-PICO-D4). Pins from the PinMap on
// https://docs.m5stack.com/en/core/ATOM%20Matrix and the M5Atom library
// (src/utility/LED_DisPlay.h: DATA_PIN 27, NUM_LEDS 25; src/M5Atom.h: Button 39).
#pragma once

#include <stdbool.h>

#include "led_logic.h"

#define BOARD_NAME "Atom Matrix"
#define BOARD_LED_GPIO 27    // 5x5 WS2812C-2020 data in
#define BOARD_BUTTON_GPIO 39 // Button under the matrix, active low, external pull-up

void led_board_init(void);
bool led_board_button_pressed(void);
// Sends the 25 pixels, already scaled to the brightness level.
void led_board_write(const led_rgb_t frame[LED_MATRIX_COUNT]);
