// SPDX-License-Identifier: MIT
// The effects here are mirrored in web_ui.html for the page's live preview. Change
// both together.
#include "led_logic.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#define PI 3.14159265358979323846
#define RAINBOW_PERIOD_MS 4000
#define BREATHE_PERIOD_MS 3000
#define BLINK_PERIOD_MS 1000
#define RIPPLE_PERIOD_MS 1600
#define SPARKLE_CYCLE_MS 1400
#define HEART_PERIOD_MS 1200

static const struct {
    const char *id;
    const char *label;
    bool uses_color;
} k_effects[LED_EFFECT_COUNT] = {
    [LED_EFFECT_RAINBOW] = {"rainbow", "Rainbow", false},
    [LED_EFFECT_BREATHE] = {"breathe", "Breathe", true},
    [LED_EFFECT_SOLID] = {"solid", "Solid", true},
    [LED_EFFECT_BLINK] = {"blink", "Blink", true},
    [LED_EFFECT_RIPPLE] = {"ripple", "Ripple", true},
    [LED_EFFECT_SPARKLE] = {"sparkle", "Sparkle", true},
    [LED_EFFECT_HEART] = {"heart", "Heart", true},
    [LED_EFFECT_OFF] = {"off", "Off", false},
};

const led_rgb_t led_palette[LED_PALETTE_SIZE] = {
    {0xff, 0x40, 0x00}, // Orange
    {0xff, 0x00, 0x00}, // Red
    {0xff, 0xc0, 0x00}, // Yellow
    {0x00, 0xff, 0x40}, // Green
    {0x00, 0xd0, 0xff}, // Cyan
    {0x00, 0x30, 0xff}, // Blue
    {0xa0, 0x00, 0xff}, // Purple
    {0xff, 0xff, 0xff}, // White
};

// Rows top to bottom, bit x set: pixel (x, y) is lit.
static const uint8_t k_heart_rows[LED_MATRIX_H] = {0x0a, 0x1f, 0x1f, 0x0e, 0x04};

const char *led_effect_id(led_effect_t effect)
{
    return effect < LED_EFFECT_COUNT ? k_effects[effect].id : "off";
}

const char *led_effect_label(led_effect_t effect)
{
    return effect < LED_EFFECT_COUNT ? k_effects[effect].label : "Off";
}

bool led_effect_parse(const char *id, led_effect_t *out)
{
    for (int i = 0; id && i < LED_EFFECT_COUNT; ++i) {
        if (strcmp(id, k_effects[i].id) == 0) {
            *out = (led_effect_t)i;
            return true;
        }
    }
    return false;
}

bool led_effect_uses_color(led_effect_t effect)
{
    return effect < LED_EFFECT_COUNT && k_effects[effect].uses_color;
}

static bool same_color(led_rgb_t a, led_rgb_t b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

led_rgb_t led_palette_next(led_rgb_t current)
{
    for (int i = 0; i < LED_PALETTE_SIZE; ++i) {
        if (same_color(led_palette[i], current)) {
            return led_palette[(i + 1) % LED_PALETTE_SIZE];
        }
    }
    return led_palette[0];
}

void led_color_to_hex(led_rgb_t color, char out[8])
{
    snprintf(out, 8, "#%02x%02x%02x", color.r, color.g, color.b);
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool led_color_parse(const char *text, led_rgb_t *out)
{
    if (!text) return false;
    if (text[0] == '#') text++;
    if (strlen(text) != 6) return false;
    uint8_t v[3];
    for (int i = 0; i < 3; ++i) {
        int hi = hex_digit(text[2 * i]);
        int lo = hex_digit(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        v[i] = (uint8_t)(hi * 16 + lo);
    }
    *out = (led_rgb_t){v[0], v[1], v[2]};
    return true;
}

// ---------------------------------------------------------------- effects ---

static led_rgb_t scale(led_rgb_t c, double k)
{
    return (led_rgb_t){(uint8_t)(c.r * k + 0.5), (uint8_t)(c.g * k + 0.5), (uint8_t)(c.b * k + 0.5)};
}

// Full saturation and value; hue in [0, 1).
static led_rgb_t hue_to_rgb(double hue)
{
    double h = hue * 6.0;
    int sector = (int)h % 6;
    double f = h - floor(h);
    uint8_t up = (uint8_t)(255 * f + 0.5);
    uint8_t down = (uint8_t)(255 * (1 - f) + 0.5);
    switch (sector) {
    case 0: return (led_rgb_t){255, up, 0};
    case 1: return (led_rgb_t){down, 255, 0};
    case 2: return (led_rgb_t){0, 255, up};
    case 3: return (led_rgb_t){0, down, 255};
    case 4: return (led_rgb_t){up, 0, 255};
    default: return (led_rgb_t){255, 0, down};
    }
}

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

static double pulse(double phase, double center)
{
    double d = (phase - center) / 0.06;
    return exp(-d * d);
}

static void fill(led_rgb_t frame[LED_MATRIX_COUNT], led_rgb_t color)
{
    for (int i = 0; i < LED_MATRIX_COUNT; ++i) frame[i] = color;
}

void led_effect_frame(const led_settings_t *settings, uint64_t now_ms, led_rgb_t frame[LED_MATRIX_COUNT])
{
    const led_rgb_t color = settings->color;
    switch (settings->effect) {
    case LED_EFFECT_RAINBOW: {
        // Diagonal bands of hue flowing towards the bottom right.
        double base = (double)(now_ms % RAINBOW_PERIOD_MS) / RAINBOW_PERIOD_MS;
        for (int y = 0; y < LED_MATRIX_H; ++y) {
            for (int x = 0; x < LED_MATRIX_W; ++x) {
                double hue = base - (x + y) / 10.0;
                frame[x + LED_MATRIX_W * y] = hue_to_rgb(hue - floor(hue));
            }
        }
        break;
    }
    case LED_EFFECT_BREATHE: {
        double phase = (double)(now_ms % BREATHE_PERIOD_MS) / BREATHE_PERIOD_MS;
        double level = (1 - cos(2 * PI * phase)) / 2;              // 0 at the start of a breath
        fill(frame, scale(color, 0.03 + 0.97 * level * level)); // Squared: looks even to the eye
        break;
    }
    case LED_EFFECT_SOLID:
        fill(frame, color);
        break;
    case LED_EFFECT_BLINK:
        fill(frame, (now_ms % BLINK_PERIOD_MS) < BLINK_PERIOD_MS / 2 ? color : (led_rgb_t){0, 0, 0});
        break;
    case LED_EFFECT_RIPPLE: {
        // A ring growing from the center to the corners.
        double radius = 3.4 * (double)(now_ms % RIPPLE_PERIOD_MS) / RIPPLE_PERIOD_MS;
        for (int y = 0; y < LED_MATRIX_H; ++y) {
            for (int x = 0; x < LED_MATRIX_W; ++x) {
                double d = sqrt((double)((x - 2) * (x - 2) + (y - 2) * (y - 2)));
                double k = 1 - fabs(d - radius);
                frame[x + LED_MATRIX_W * y] = scale(color, k > 0 ? k * k : 0);
            }
        }
        break;
    }
    case LED_EFFECT_SPARKLE:
        // Each pixel has its own cycle; in about one cycle out of three it flashes and fades.
        for (int i = 0; i < LED_MATRIX_COUNT; ++i) {
            uint64_t t = now_ms + hash32((uint32_t)i + 1) % SPARKLE_CYCLE_MS;
            uint32_t cycle = (uint32_t)(t / SPARKLE_CYCLE_MS);
            double u = (double)(t % SPARKLE_CYCLE_MS) / SPARKLE_CYCLE_MS;
            bool lit = hash32(cycle * 31u + (uint32_t)i) % 3 == 0;
            frame[i] = scale(color, 0.06 + (lit ? 0.94 * (1 - u) * (1 - u) : 0));
        }
        break;
    case LED_EFFECT_HEART: {
        // Two beats, then a pause.
        double phase = (double)(now_ms % HEART_PERIOD_MS) / HEART_PERIOD_MS;
        double beat = fmax(pulse(phase, 0.08), 0.7 * pulse(phase, 0.30));
        led_rgb_t lit = scale(color, 0.35 + 0.65 * beat);
        for (int y = 0; y < LED_MATRIX_H; ++y) {
            for (int x = 0; x < LED_MATRIX_W; ++x) {
                frame[x + LED_MATRIX_W * y] = (k_heart_rows[y] >> x) & 1 ? lit : (led_rgb_t){0, 0, 0};
            }
        }
        break;
    }
    default:
        fill(frame, (led_rgb_t){0, 0, 0});
        break;
    }
}

uint8_t led_level(uint8_t brightness)
{
    if (brightness == 0) return 0;
    if (brightness > 100) brightness = 100;
    unsigned level = (brightness * LED_MAX_LEVEL + 50) / 100;
    return (uint8_t)(level ? level : 1);
}

void led_frame_apply_level(led_rgb_t frame[LED_MATRIX_COUNT], uint8_t level)
{
    for (int i = 0; i < LED_MATRIX_COUNT; ++i) {
        frame[i].r = (uint8_t)((frame[i].r * level + 127) / 255);
        frame[i].g = (uint8_t)((frame[i].g * level + 127) / 255);
        frame[i].b = (uint8_t)((frame[i].b * level + 127) / 255);
    }
}

// ------------------------------------------------------------ scroll text ---

// Columns left to right, bit y set: pixel (column, y) is lit.
static const struct {
    char ch;
    uint8_t width;
    uint8_t cols[5];
} k_font[] = {
    {'0', 3, {0x1f, 0x11, 0x1f}},
    {'1', 3, {0x12, 0x1f, 0x10}},
    {'2', 3, {0x1d, 0x15, 0x17}},
    {'3', 3, {0x15, 0x15, 0x1f}},
    {'4', 3, {0x07, 0x04, 0x1f}},
    {'5', 3, {0x17, 0x15, 0x1d}},
    {'6', 3, {0x1f, 0x15, 0x1d}},
    {'7', 3, {0x01, 0x01, 0x1f}},
    {'8', 3, {0x1f, 0x15, 0x1f}},
    {'9', 3, {0x17, 0x15, 0x1f}},
    {'.', 1, {0x10}},
    {':', 1, {0x0a}},
    {'-', 2, {0x04, 0x04}},
    {' ', 2, {0x00, 0x00}},
    {'N', 4, {0x1f, 0x02, 0x04, 0x1f}},
    {'O', 4, {0x0e, 0x11, 0x11, 0x0e}},
    {'W', 5, {0x0f, 0x10, 0x0c, 0x10, 0x0f}},
    {'I', 3, {0x11, 0x1f, 0x11}},
    {'F', 3, {0x1f, 0x05, 0x01}},
};

static bool scroll_push(led_scroll_t *scroll, uint8_t col)
{
    if (scroll->len >= LED_SCROLL_MAX_COLS) return false;
    scroll->cols[scroll->len++] = col;
    return true;
}

void led_scroll_start(led_scroll_t *scroll, const char *text, led_rgb_t color, uint64_t now_ms)
{
    memset(scroll, 0, sizeof(*scroll));
    scroll->color = color;
    scroll->start_ms = now_ms;
    // Start and end with a blank matrix so the text slides in and out.
    for (int i = 0; i < LED_MATRIX_W; ++i) scroll_push(scroll, 0);
    bool first = true;
    for (const char *p = text; p && *p; ++p) {
        char ch = (*p >= 'a' && *p <= 'z') ? (char)(*p - 'a' + 'A') : *p;
        for (size_t g = 0; g < sizeof(k_font) / sizeof(k_font[0]); ++g) {
            if (k_font[g].ch != ch) continue;
            // Keep room for the gap, the glyph and the lead-out.
            if (scroll->len + 1 + k_font[g].width + LED_MATRIX_W > LED_SCROLL_MAX_COLS) break;
            if (!first) scroll_push(scroll, 0);
            for (int c = 0; c < k_font[g].width; ++c) scroll_push(scroll, k_font[g].cols[c]);
            first = false;
            break;
        }
    }
    for (int i = 0; i < LED_MATRIX_W; ++i) scroll_push(scroll, 0);
    scroll->active = true;
}

bool led_scroll_frame(led_scroll_t *scroll, uint64_t now_ms, led_rgb_t frame[LED_MATRIX_COUNT])
{
    uint64_t offset = now_ms >= scroll->start_ms ? (now_ms - scroll->start_ms) / LED_SCROLL_STEP_MS : 0;
    if (!scroll->active || offset + LED_MATRIX_W > scroll->len) {
        scroll->active = false;
        return false;
    }
    for (int x = 0; x < LED_MATRIX_W; ++x) {
        uint8_t col = scroll->cols[offset + (uint64_t)x];
        for (int y = 0; y < LED_MATRIX_H; ++y) {
            frame[x + LED_MATRIX_W * y] = (col >> y) & 1 ? scroll->color : (led_rgb_t){0, 0, 0};
        }
    }
    return true;
}

// ----------------------------------------------------------------- button ---

void led_button_init(led_button_t *button, bool pressed, uint64_t now_ms)
{
    *button = (led_button_t){
        .raw = pressed,
        .pressed = pressed,
        // A button held at start-up does nothing until it is released.
        .long_reported = pressed,
        .raw_since = now_ms,
        .press_at = now_ms,
    };
}

led_btn_event_t led_button_update(led_button_t *button, bool pressed, uint64_t now_ms)
{
    if (pressed != button->raw) {
        button->raw = pressed;
        button->raw_since = now_ms;
    }
    if (button->raw != button->pressed && now_ms - button->raw_since >= LED_BTN_DEBOUNCE_MS) {
        button->pressed = button->raw;
        if (button->pressed) {
            button->press_at = now_ms;
            button->long_reported = false;
        } else if (!button->long_reported) {
            if (button->click_pending) {
                button->click_pending = false;
                return LED_BTN_DOUBLE_CLICK;
            }
            button->click_pending = true;
            button->release_at = now_ms;
        }
    }
    if (button->pressed && !button->long_reported && now_ms - button->press_at >= LED_BTN_LONG_PRESS_MS) {
        button->long_reported = true;
        button->click_pending = false;
        return LED_BTN_LONG_PRESS;
    }
    if (button->click_pending && !button->pressed && now_ms - button->release_at >= LED_BTN_DOUBLE_GAP_MS) {
        button->click_pending = false;
        return LED_BTN_CLICK;
    }
    return LED_BTN_NONE;
}

// --------------------------------------------------------------- settings ---

void led_settings_next_effect(led_settings_t *settings)
{
    settings->effect = (led_effect_t)((settings->effect + 1) % LED_EFFECT_COUNT);
}

void led_settings_next_color(led_settings_t *settings)
{
    settings->color = led_palette_next(settings->color);
    // A new color is only visible in an effect that uses it.
    if (!led_effect_uses_color(settings->effect)) {
        settings->effect = LED_EFFECT_SOLID;
    }
}

static bool fail(char *err, size_t err_len, const char *message)
{
    if (err && err_len) snprintf(err, err_len, "%s", message);
    return false;
}

bool led_settings_apply_json(led_settings_t *settings, const char *json, char *err, size_t err_len)
{
    cJSON *root = cJSON_Parse(json);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return fail(err, err_len, "expected a JSON object");
    }
    led_settings_t next = *settings;
    bool ok = true;
    const cJSON *item;

    if ((item = cJSON_GetObjectItemCaseSensitive(root, "next"))) {
        const char *what = cJSON_GetStringValue(item);
        if (what && strcmp(what, "effect") == 0) {
            led_settings_next_effect(&next);
        } else if (what && strcmp(what, "color") == 0) {
            led_settings_next_color(&next);
        } else {
            ok = fail(err, err_len, "next must be \"effect\" or \"color\"");
        }
    }
    if (ok && (item = cJSON_GetObjectItemCaseSensitive(root, "effect"))) {
        if (!led_effect_parse(cJSON_GetStringValue(item), &next.effect)) {
            ok = fail(err, err_len, "unknown effect");
        }
    }
    if (ok && (item = cJSON_GetObjectItemCaseSensitive(root, "color"))) {
        if (!led_color_parse(cJSON_GetStringValue(item), &next.color)) {
            ok = fail(err, err_len, "color must be #rrggbb");
        }
    }
    if (ok && (item = cJSON_GetObjectItemCaseSensitive(root, "brightness"))) {
        double v = cJSON_GetNumberValue(item);
        if (!cJSON_IsNumber(item) || v < 0 || v > 100) {
            ok = fail(err, err_len, "brightness must be 0..100");
        } else {
            next.brightness = (uint8_t)(v + 0.5);
        }
    }
    cJSON_Delete(root);
    if (ok) *settings = next;
    return ok;
}

int led_status_json(const led_settings_t *settings, const led_status_info_t *info, char *buf, size_t len)
{
    char color[8];
    led_color_to_hex(settings->color, color);
    int n = snprintf(buf, len, "{\"board\":\"%s\",\"effect\":\"%s\",\"effects\":[", info->board,
                     led_effect_id(settings->effect));
    for (int i = 0; i < LED_EFFECT_COUNT && n >= 0 && (size_t)n < len; ++i) {
        n += snprintf(buf + n, len - n, "%s{\"id\":\"%s\",\"label\":\"%s\",\"color\":%s}", i ? "," : "",
                      k_effects[i].id, k_effects[i].label, k_effects[i].uses_color ? "true" : "false");
    }
    if (n >= 0 && (size_t)n < len) {
        n += snprintf(buf + n, len - n, "],\"palette\":[");
    }
    for (int i = 0; i < LED_PALETTE_SIZE && n >= 0 && (size_t)n < len; ++i) {
        char hex[8];
        led_color_to_hex(led_palette[i], hex);
        n += snprintf(buf + n, len - n, "%s\"%s\"", i ? "," : "", hex);
    }
    if (n >= 0 && (size_t)n < len) {
        n += snprintf(buf + n, len - n, "],\"color\":\"%s\",\"brightness\":%u,\"ip\":\"%s\",\"hub\":%s}", color,
                      (unsigned)settings->brightness, info->ip, info->hub_connected ? "true" : "false");
    }
    return n;
}
