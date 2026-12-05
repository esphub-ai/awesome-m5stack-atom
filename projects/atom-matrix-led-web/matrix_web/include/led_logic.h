// SPDX-License-Identifier: MIT
// Hardware-independent part of the Atom Matrix LED Web app: the 5x5 effects, the
// brightness limit, the scrolling text, the button state machine and the JSON state
// API. The host simulation compiles this file unchanged.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Pixel (x, y) is index x + 5 * y, the order of the M5Atom library's drawpix(x, y).
#define LED_MATRIX_W 5
#define LED_MATRIX_H 5
#define LED_MATRIX_COUNT (LED_MATRIX_W * LED_MATRIX_H)

typedef enum {
    LED_EFFECT_RAINBOW,
    LED_EFFECT_BREATHE,
    LED_EFFECT_SOLID,
    LED_EFFECT_BLINK,
    LED_EFFECT_RIPPLE,
    LED_EFFECT_SPARKLE,
    LED_EFFECT_HEART,
    LED_EFFECT_OFF,
    LED_EFFECT_COUNT,
} led_effect_t;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} led_rgb_t;

// What the user chooses. Brightness is a percentage of LED_MAX_LEVEL.
typedef struct {
    led_effect_t effect;
    led_rgb_t color; // Used by every effect except rainbow and off
    uint8_t brightness;
} led_settings_t;

#define LED_DEFAULT_BRIGHTNESS 50
#define LED_SETTINGS_DEFAULT() \
    ((led_settings_t){.effect = LED_EFFECT_RAINBOW, .color = {0xff, 0x40, 0x00}, .brightness = LED_DEFAULT_BRIGHTNESS})

// "rainbow", "breathe", ...: the names used by the web API and the led command.
const char *led_effect_id(led_effect_t effect);
// "Rainbow", "Breathe", ...: the names shown in the web page.
const char *led_effect_label(led_effect_t effect);
bool led_effect_parse(const char *id, led_effect_t *out);
bool led_effect_uses_color(led_effect_t effect);

// Holding the button steps through these colors.
#define LED_PALETTE_SIZE 8
#define LED_STATUS_JSON_MAX 1024
extern const led_rgb_t led_palette[LED_PALETTE_SIZE];
// The palette color after the first palette entry equal to current, or the first entry.
led_rgb_t led_palette_next(led_rgb_t current);

void led_color_to_hex(led_rgb_t color, char out[8]);
// Accepts "#rrggbb" or "rrggbb".
bool led_color_parse(const char *text, led_rgb_t *out);

// The 25 8-bit colors the effect shows at now_ms, before the brightness is applied.
void led_effect_frame(const led_settings_t *settings, uint64_t now_ms, led_rgb_t frame[LED_MATRIX_COUNT]);

// M5Stack warns that a bright, fully lit matrix overheats the LEDs and the acrylic
// cover; its M5Atom library maps brightness 0..100 to a FastLED level of 0..40.
// 100 % here is the same level 40 of 255.
#define LED_MAX_LEVEL 40
// The level for a percentage: 0 is off, anything else at least 1.
uint8_t led_level(uint8_t brightness);
// Scales every pixel by level / 255.
void led_frame_apply_level(led_rgb_t frame[LED_MATRIX_COUNT], uint8_t level);

// Text scrolled right to left across the matrix, one column every LED_SCROLL_STEP_MS.
// The font has digits, '.', ':', '-', ' ' and the letters of "NO WIFI"; other
// characters are skipped.
#define LED_SCROLL_STEP_MS 120
#define LED_SCROLL_MAX_COLS 112
typedef struct {
    bool active;
    led_rgb_t color;
    uint64_t start_ms;
    uint16_t len;                       // Columns, including the blank lead-in and lead-out
    uint8_t cols[LED_SCROLL_MAX_COLS];  // Bit y set: pixel (column, y) is lit
} led_scroll_t;

void led_scroll_start(led_scroll_t *scroll, const char *text, led_rgb_t color, uint64_t now_ms);
// Draws the scroll at now_ms into frame. Returns false, and clears active, once the
// text has left the matrix.
bool led_scroll_frame(led_scroll_t *scroll, uint64_t now_ms, led_rgb_t frame[LED_MATRIX_COUNT]);

// The button under the matrix: debounced. A click is reported once no second click
// follows within LED_BTN_DOUBLE_GAP_MS; holding it is a long press. A click followed
// by a hold counts as the hold.
typedef enum {
    LED_BTN_NONE,
    LED_BTN_CLICK,
    LED_BTN_DOUBLE_CLICK,
    LED_BTN_LONG_PRESS,
} led_btn_event_t;

#define LED_BTN_DEBOUNCE_MS 30
#define LED_BTN_LONG_PRESS_MS 700
#define LED_BTN_DOUBLE_GAP_MS 300

typedef struct {
    bool raw;            // Last sampled level, true while pressed
    bool pressed;        // Debounced level
    bool long_reported;  // The current press already fired LED_BTN_LONG_PRESS
    bool click_pending;  // Released after a short press, waiting for a second click
    uint64_t raw_since;  // When raw last changed
    uint64_t press_at;   // When the debounced press started
    uint64_t release_at; // When the pending click was released
} led_button_t;

void led_button_init(led_button_t *button, bool pressed, uint64_t now_ms);
led_btn_event_t led_button_update(led_button_t *button, bool pressed, uint64_t now_ms);

// What a click and a long press do.
void led_settings_next_effect(led_settings_t *settings);
void led_settings_next_color(led_settings_t *settings);

// Applies a JSON object such as {"effect":"solid","color":"#00ff88","brightness":50}
// or {"next":"effect"}. Fields that are absent keep their value. On error the settings
// are unchanged and err holds a message.
bool led_settings_apply_json(led_settings_t *settings, const char *json, char *err, size_t err_len);

typedef struct {
    const char *board;   // "Atom Matrix"
    const char *ip;      // "" while offline
    bool hub_connected;
} led_status_info_t;

// {"board":...,"effect":...,"effects":[...],"palette":[...],"color":"#rrggbb","brightness":50,"ip":...,"hub":true}
// Returns the length like snprintf.
int led_status_json(const led_settings_t *settings, const led_status_info_t *info, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
