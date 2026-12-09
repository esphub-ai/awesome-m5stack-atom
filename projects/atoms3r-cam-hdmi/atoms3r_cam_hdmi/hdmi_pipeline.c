// SPDX-License-Identifier: MIT
#include "hdmi_pipeline.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const hdmi_mode_spec_t k_mode_specs[3] = {
    {
        .mode = HDMI_MODE_HD,
        .logical_w = 640,
        .logical_h = 360,
        .scale = 2,
        .cam_w = 640,
        .cam_h = 480,
        .name = "hd",
        .label = "640x360 16:9",
    },
    {
        .mode = HDMI_MODE_FAST,
        .logical_w = 320,
        .logical_h = 180,
        .scale = 4,
        .cam_w = 320,
        .cam_h = 240,
        .name = "fast",
        .label = "320x180 FAST",
    },
    {
        .mode = HDMI_MODE_FULL,
        .logical_w = 640,
        .logical_h = 360,
        .scale = 2,
        .cam_w = 320,
        .cam_h = 240,
        .name = "full",
        .label = "480x360 4:3",
    },
};

const hdmi_mode_spec_t *hdmi_mode_spec(hdmi_mode_t mode)
{
    if ((int)mode < 0 || (int)mode >= 3) {
        return &k_mode_specs[HDMI_MODE_HD];
    }
    return &k_mode_specs[mode];
}

bool hdmi_mode_from_name(const char *name, hdmi_mode_t *out_mode)
{
    if (!name || !out_mode) {
        return false;
    }
    if (strcmp(name, "hd") == 0 || strcmp(name, "vga") == 0) {
        *out_mode = HDMI_MODE_HD;
        return true;
    }
    if (strcmp(name, "fast") == 0 || strcmp(name, "qvga") == 0) {
        *out_mode = HDMI_MODE_FAST;
        return true;
    }
    if (strcmp(name, "full") == 0 || strcmp(name, "4:3") == 0 || strcmp(name, "fit") == 0) {
        *out_mode = HDMI_MODE_FULL;
        return true;
    }
    return false;
}

uint16_t hdmi_rgb565_be(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t native = (uint16_t)(((uint16_t)(r & 0xF8u) << 8) |
                                 ((uint16_t)(g & 0xFCu) << 3) |
                                 ((uint16_t)b >> 3));
    return (uint16_t)((native >> 8) | (native << 8));
}

static inline uint16_t darken_be_rgb565(uint16_t px_be)
{
    uint16_t native = (uint16_t)((px_be >> 8) | (px_be << 8));
    /* Quarter-brightness tint for crisp OSD contrast over bright scenes */
    uint16_t dim = (uint16_t)((native >> 2) & 0x39E7u);
    return (uint16_t)((dim >> 8) | (dim << 8));
}

/* Minimal original 5x7 uppercase + digits + symbols pixel patterns (MSB bit 4 = leftmost pixel). */
typedef struct {
    char ch;
    uint8_t rows[7];
} glyph_5x7_t;

static const glyph_5x7_t k_glyphs[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}},
    {':', {0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00}},
    {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
    {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'>', {0x10, 0x08, 0x04, 0x02, 0x04, 0x08, 0x10}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
    {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x0E, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
};

static const uint8_t *find_glyph(char c)
{
    char up = (char)toupper((unsigned char)c);
    for (size_t i = 0; i < sizeof(k_glyphs) / sizeof(k_glyphs[0]); ++i) {
        if (k_glyphs[i].ch == up) {
            return k_glyphs[i].rows;
        }
    }
    return k_glyphs[0].rows;
}

static void fill_rect(
    uint16_t *buf, uint16_t bw, uint16_t bh,
    int x, int y, int w, int h, uint16_t color_be)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > bw) { w = (int)bw - x; }
    if (y + h > bh) { h = (int)bh - y; }
    if (w <= 0 || h <= 0) {
        return;
    }
    for (int row = y; row < y + h; ++row) {
        uint16_t *dst = buf + (size_t)row * bw + x;
        for (int col = 0; col < w; ++col) {
            dst[col] = color_be;
        }
    }
}

static void tint_rect(
    uint16_t *buf, uint16_t bw, uint16_t bh,
    int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > bw) { w = (int)bw - x; }
    if (y + h > bh) { h = (int)bh - y; }
    if (w <= 0 || h <= 0) {
        return;
    }
    for (int row = y; row < y + h; ++row) {
        uint16_t *dst = buf + (size_t)row * bw + x;
        for (int col = 0; col < w; ++col) {
            dst[col] = darken_be_rgb565(dst[col]);
        }
    }
}

static void draw_rect_border(
    uint16_t *buf, uint16_t bw, uint16_t bh,
    int x, int y, int w, int h, uint16_t color_be)
{
    fill_rect(buf, bw, bh, x, y, w, 1, color_be);
    fill_rect(buf, bw, bh, x, y + h - 1, w, 1, color_be);
    fill_rect(buf, bw, bh, x, y, 1, h, color_be);
    fill_rect(buf, bw, bh, x + w - 1, y, 1, h, color_be);
}

static void draw_text(
    uint16_t *buf, uint16_t bw, uint16_t bh,
    int x, int y, const char *text, int scale, uint16_t color_be)
{
    if (!text || scale < 1) {
        return;
    }
    int cx = x;
    for (const char *p = text; *p; ++p) {
        const uint8_t *rows = find_glyph(*p);
        for (int r = 0; r < 7; ++r) {
            uint8_t bits = rows[r];
            for (int c = 0; c < 5; ++c) {
                if (bits & (1u << (4 - c))) {
                    fill_rect(buf, bw, bh, cx + c * scale, y + r * scale, scale, scale, color_be);
                }
            }
        }
        cx += 6 * scale;
    }
}

static int text_width(const char *text, int scale)
{
    if (!text || !*text) {
        return 0;
    }
    size_t n = strlen(text);
    return (int)(n * 6u - 1u) * scale;
}

bool hdmi_pipeline_process_frame(
    const uint16_t *src_be,
    uint16_t src_w,
    uint16_t src_h,
    hdmi_mode_t mode,
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h)
{
    if (!src_be || !dst_be || src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0) {
        return false;
    }

    if (mode == HDMI_MODE_FULL && src_w == 320 && src_h == 240 && dst_w == 640 && dst_h == 360) {
        /* Exact 1.5x upscale (320x240 -> 480x360) centered inside 640x360 with dark matte pillars.
         * Every 2x2 source pixel block maps cleanly to 3x3 destination pixels (2 -> 3 horizontally
         * and 2 -> 3 vertically) for zero-floating-point, high-speed PSRAM copy. */
        const uint16_t pillar = hdmi_rgb565_be(12, 14, 18);
        const uint16_t divider = hdmi_rgb565_be(36, 42, 54);
        const int pad_x = 80;
        for (int sy = 0; sy < 240; sy += 2) {
            int dy0 = (sy / 2) * 3;
            const uint16_t *s0 = src_be + (size_t)sy * 320u;
            const uint16_t *s1 = s0 + 320u;
            uint16_t *d0 = dst_be + (size_t)dy0 * 640u;
            uint16_t *d1 = d0 + 640u;
            uint16_t *d2 = d1 + 640u;

            for (int x = 0; x < pad_x - 1; ++x) {
                d0[x] = pillar; d1[x] = pillar; d2[x] = pillar;
                d0[639 - x] = pillar; d1[639 - x] = pillar; d2[639 - x] = pillar;
            }
            d0[pad_x - 1] = divider; d1[pad_x - 1] = divider; d2[pad_x - 1] = divider;
            d0[pad_x + 480] = divider; d1[pad_x + 480] = divider; d2[pad_x + 480] = divider;

            uint16_t *o0 = d0 + pad_x;
            uint16_t *o1 = d1 + pad_x;
            uint16_t *o2 = d2 + pad_x;
            for (int sx = 0; sx < 320; sx += 2) {
                uint16_t p00 = s0[sx];
                uint16_t p01 = s0[sx + 1];
                uint16_t p10 = s1[sx];
                uint16_t p11 = s1[sx + 1];

                o0[0] = p00; o0[1] = p00; o0[2] = p01;
                o1[0] = p00; o1[1] = p00; o1[2] = p01;
                o2[0] = p10; o2[1] = p10; o2[2] = p11;
                o0 += 3; o1 += 3; o2 += 3;
            }
        }
        return true;
    }

    /* Fast path: exact width match with vertical center-crop (HD 640x480->640x360, FAST 320x240->320x180). */
    if (src_w == dst_w && src_h >= dst_h) {
        size_t y_off = (size_t)(src_h - dst_h) / 2u;
        memcpy(dst_be, src_be + y_off * src_w, (size_t)dst_w * (size_t)dst_h * sizeof(uint16_t));
        return true;
    }

    /* Generic nearest-neighbor center-crop / letterbox fallback if sensor delivers an unexpected size. */
    const uint16_t bg = hdmi_rgb565_be(10, 12, 16);
    fill_rect(dst_be, dst_w, dst_h, 0, 0, dst_w, dst_h, bg);
    for (uint16_t dy = 0; dy < dst_h; ++dy) {
        uint16_t sy = (uint16_t)(((uint32_t)dy * src_h) / dst_h);
        const uint16_t *srow = src_be + (size_t)sy * src_w;
        uint16_t *drow = dst_be + (size_t)dy * dst_w;
        for (uint16_t dx = 0; dx < dst_w; ++dx) {
            uint16_t sx = (uint16_t)(((uint32_t)dx * src_w) / dst_w);
            drow[dx] = srow[sx];
        }
    }
    return true;
}

void hdmi_pipeline_draw_osd(
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h,
    const hdmi_hud_state_t *hud)
{
    if (!dst_be || !hud || !hud->osd_enabled) {
        return;
    }
    const hdmi_mode_spec_t *spec = hdmi_mode_spec(hud->mode);
    const char *sensor = (hud->sensor_name && hud->sensor_name[0]) ? hud->sensor_name : "CAM";

    char line[96];
    if (hud->colorbar_enabled) {
        snprintf(line, sizeof(line), "TEST BAR | %s | 720P60", spec->label);
    } else if (hud->camera_ready) {
        snprintf(
            line,
            sizeof(line),
            "%s | %s | %.1f FPS | 720P60",
            sensor,
            spec->label,
            (double)hud->fps);
    } else {
        snprintf(line, sizeof(line), "NO CAMERA | %s | 720P60", spec->label);
    }

    const int scale = 1;
    const int pad_x = (dst_w >= 640) ? 8 : 5;
    const int pad_y = (dst_w >= 640) ? 5 : 4;
    const int margin = (dst_w >= 640) ? 10 : 6;
    const int dot_sz = 5;
    const int dot_gap = 6;

    int tw = text_width(line, scale);
    int box_w = pad_x * 2 + dot_sz + dot_gap + tw;
    int box_h = pad_y * 2 + 7 * scale;

    if (margin + box_w > (int)dst_w - margin) {
        /* Shorter label on narrow 320px canvas if needed */
        snprintf(line, sizeof(line), "%s %.1fFPS 720P", sensor, (double)hud->fps);
        tw = text_width(line, scale);
        box_w = pad_x * 2 + dot_sz + dot_gap + tw;
    }

    tint_rect(dst_be, dst_w, dst_h, margin, margin, box_w, box_h);
    draw_rect_border(dst_be, dst_w, dst_h, margin, margin, box_w, box_h, hdmi_rgb565_be(90, 108, 130));

    uint16_t dot_col = hud->colorbar_enabled
                           ? hdmi_rgb565_be(250, 204, 21)
                           : (hud->camera_ready ? hdmi_rgb565_be(34, 197, 94) : hdmi_rgb565_be(239, 68, 68));
    fill_rect(dst_be, dst_w, dst_h, margin + pad_x, margin + pad_y + 1, dot_sz, dot_sz, dot_col);
    draw_text(
        dst_be, dst_w, dst_h,
        margin + pad_x + dot_sz + dot_gap,
        margin + pad_y,
        line,
        scale,
        hdmi_rgb565_be(241, 245, 249));
}

void hdmi_pipeline_render_colorbar(
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h,
    const hdmi_hud_state_t *hud)
{
    if (!dst_be || dst_w == 0 || dst_h == 0) {
        return;
    }

    /* Standard 75% SMPTE bars (top 67%) */
    const uint16_t top_bars[7] = {
        hdmi_rgb565_be(191, 191, 191), /* 75% white */
        hdmi_rgb565_be(191, 191, 0),   /* yellow */
        hdmi_rgb565_be(0, 191, 191),   /* cyan */
        hdmi_rgb565_be(0, 191, 0),     /* green */
        hdmi_rgb565_be(191, 0, 191),   /* magenta */
        hdmi_rgb565_be(191, 0, 0),     /* red */
        hdmi_rgb565_be(0, 0, 191),     /* blue */
    };
    const uint16_t mid_bars[7] = {
        hdmi_rgb565_be(0, 0, 191),     /* blue */
        hdmi_rgb565_be(19, 19, 19),    /* black */
        hdmi_rgb565_be(191, 0, 191),   /* magenta */
        hdmi_rgb565_be(19, 19, 19),    /* black */
        hdmi_rgb565_be(0, 191, 191),   /* cyan */
        hdmi_rgb565_be(19, 19, 19),    /* black */
        hdmi_rgb565_be(191, 191, 191), /* 75% white */
    };

    int y_mid = (dst_h * 67) / 100;
    int y_bot = (dst_h * 75) / 100;

    for (int i = 0; i < 7; ++i) {
        int x0 = (i * (int)dst_w) / 7;
        int x1 = ((i + 1) * (int)dst_w) / 7;
        fill_rect(dst_be, dst_w, dst_h, x0, 0, x1 - x0, y_mid, top_bars[i]);
        fill_rect(dst_be, dst_w, dst_h, x0, y_mid, x1 - x0, y_bot - y_mid, mid_bars[i]);
    }

    /* Bottom PLUGE / reference strip */
    int bot_h = (int)dst_h - y_bot;
    int b0 = (dst_w * 18) / 100;
    int b1 = (dst_w * 36) / 100;
    int b2 = (dst_w * 54) / 100;
    int b3 = (dst_w * 72) / 100;
    int b4 = (dst_w * 86) / 100;
    fill_rect(dst_be, dst_w, dst_h, 0, y_bot, b0, bot_h, hdmi_rgb565_be(0, 33, 76));
    fill_rect(dst_be, dst_w, dst_h, b0, y_bot, b1 - b0, bot_h, hdmi_rgb565_be(255, 255, 255));
    fill_rect(dst_be, dst_w, dst_h, b1, y_bot, b2 - b1, bot_h, hdmi_rgb565_be(50, 0, 106));
    fill_rect(dst_be, dst_w, dst_h, b2, y_bot, b3 - b2, bot_h, hdmi_rgb565_be(19, 19, 19));
    fill_rect(dst_be, dst_w, dst_h, b3, y_bot, b4 - b3, bot_h, hdmi_rgb565_be(29, 29, 29));
    fill_rect(dst_be, dst_w, dst_h, b4, y_bot, (int)dst_w - b4, bot_h, hdmi_rgb565_be(19, 19, 19));

    /* Centered nameplate */
    const int scale = (dst_w >= 640) ? 2 : 1;
    const char *title = "ATOMS3R-CAM HDMI";
    const char *sub = "ATOMIC DISPLAY BASE | 1280X720 60HZ";
    int w1 = text_width(title, scale);
    int w2 = text_width(sub, 1);
    int card_w = (w1 > w2 ? w1 : w2) + 32;
    int card_h = 7 * scale + 7 + 26;
    int cx = ((int)dst_w - card_w) / 2;
    int cy = (y_mid - card_h) / 2;

    fill_rect(dst_be, dst_w, dst_h, cx, cy, card_w, card_h, hdmi_rgb565_be(15, 23, 42));
    draw_rect_border(dst_be, dst_w, dst_h, cx, cy, card_w, card_h, hdmi_rgb565_be(148, 163, 184));
    draw_text(
        dst_be, dst_w, dst_h,
        cx + (card_w - w1) / 2,
        cy + 9,
        title,
        scale,
        hdmi_rgb565_be(248, 250, 252));
    draw_text(
        dst_be, dst_w, dst_h,
        cx + (card_w - w2) / 2,
        cy + 9 + 7 * scale + 8,
        sub,
        1,
        hdmi_rgb565_be(148, 163, 184));

    if (hud && hud->osd_enabled) {
        hdmi_pipeline_draw_osd(dst_be, dst_w, dst_h, hud);
    }
}

void hdmi_pipeline_render_status_screen(
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h,
    const char *headline,
    const char *detail,
    const hdmi_hud_state_t *hud)
{
    if (!dst_be || dst_w == 0 || dst_h == 0) {
        return;
    }

    const uint16_t bg = hdmi_rgb565_be(11, 15, 25);
    const uint16_t card = hdmi_rgb565_be(19, 27, 46);
    const uint16_t border = hdmi_rgb565_be(51, 65, 85);
    const uint16_t accent = hdmi_rgb565_be(56, 189, 248);
    const uint16_t fg = hdmi_rgb565_be(241, 245, 249);
    const uint16_t muted = hdmi_rgb565_be(148, 163, 184);

    fill_rect(dst_be, dst_w, dst_h, 0, 0, dst_w, dst_h, bg);

    int margin_x = (int)dst_w / 10;
    int margin_y = (int)dst_h / 6;
    int card_w = (int)dst_w - margin_x * 2;
    int card_h = (int)dst_h - margin_y * 2;
    fill_rect(dst_be, dst_w, dst_h, margin_x, margin_y, card_w, card_h, card);
    draw_rect_border(dst_be, dst_w, dst_h, margin_x, margin_y, card_w, card_h, border);
    fill_rect(dst_be, dst_w, dst_h, margin_x, margin_y, card_w, 4, accent);

    const int title_scale = (dst_w >= 640) ? 2 : 1;
    int px = margin_x + (dst_w >= 640 ? 24 : 12);
    int py = margin_y + (dst_w >= 640 ? 24 : 14);

    draw_text(dst_be, dst_w, dst_h, px, py, "ATOMS3R-CAM -> HDMI", title_scale, fg);
    py += 7 * title_scale + (dst_w >= 640 ? 14 : 8);

    if (headline && headline[0]) {
        draw_text(dst_be, dst_w, dst_h, px, py, headline, 1, accent);
        py += 16;
    }
    if (detail && detail[0]) {
        draw_text(dst_be, dst_w, dst_h, px, py, detail, 1, muted);
        py += 20;
    }

    if (hud) {
        const hdmi_mode_spec_t *spec = hdmi_mode_spec(hud->mode);
        char info1[96];
        char info2[96];
        snprintf(
            info1,
            sizeof(info1),
            "OUTPUT: 1280X720 60HZ | LOGICAL: %s",
            spec->label);
        snprintf(
            info2,
            sizeof(info2),
            "SENSOR: %s | FLIP:%d MIRROR:%d | OSD:%s",
            (hud->sensor_name && hud->sensor_name[0]) ? hud->sensor_name : "PENDING",
            hud->vflip,
            hud->hmirror,
            hud->osd_enabled ? "ON" : "OFF");
        draw_text(dst_be, dst_w, dst_h, px, py, info1, 1, fg);
        py += 14;
        draw_text(dst_be, dst_w, dst_h, px, py, info2, 1, muted);
    }
}
