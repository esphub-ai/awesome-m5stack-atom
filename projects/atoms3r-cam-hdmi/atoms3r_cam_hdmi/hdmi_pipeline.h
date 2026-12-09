// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HDMI_OUTPUT_WIDTH   1280
#define HDMI_OUTPUT_HEIGHT  720
#define HDMI_OUTPUT_HZ      60
#define HDMI_PIXEL_CLOCK_HZ 74250000u

#define HDMI_MAX_LOGICAL_W  640
#define HDMI_MAX_LOGICAL_H  360

typedef enum {
    HDMI_MODE_HD = 0,   /* VGA 640x480 -> center 640x360 16:9 crop, FPGA 2x2 -> 1280x720@60 */
    HDMI_MODE_FAST = 1, /* QVGA 320x240 -> center 320x180 16:9 crop, FPGA 4x4 -> 1280x720@60 */
    HDMI_MODE_FULL = 2, /* QVGA 320x240 -> 1.5x scale 480x360 4:3 centered in 640x360, FPGA 2x2 -> 1280x720@60 */
} hdmi_mode_t;

typedef struct {
    hdmi_mode_t mode;
    uint16_t logical_w;
    uint16_t logical_h;
    uint8_t scale;
    uint16_t cam_w;
    uint16_t cam_h;
    const char *name;
    const char *label;
} hdmi_mode_spec_t;

typedef struct {
    const char *sensor_name;
    hdmi_mode_t mode;
    float fps;
    uint32_t frame_count;
    bool camera_ready;
    bool hdmi_ready;
    bool osd_enabled;
    bool colorbar_enabled;
    int vflip;
    int hmirror;
} hdmi_hud_state_t;

const hdmi_mode_spec_t *hdmi_mode_spec(hdmi_mode_t mode);
bool hdmi_mode_from_name(const char *name, hdmi_mode_t *out_mode);

/* Pack 8-bit RGB into big-endian RGB565 (matching esp_camera PIXFORMAT_RGB565 and lgfx::swap565_t). */
uint16_t hdmi_rgb565_be(uint8_t r, uint8_t g, uint8_t b);

/* Process a raw camera RGB565 (big-endian) frame into the logical HDMI staging buffer.
 * Supports HD 16:9 crop (640x480->640x360), FAST 16:9 crop (320x240->320x180),
 * and FULL 4:3 1.5x pillarbox (320x240->480x360 centered on 640x360). */
bool hdmi_pipeline_process_frame(
    const uint16_t *src_be,
    uint16_t src_w,
    uint16_t src_h,
    hdmi_mode_t mode,
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h);

/* Render a broadcast SMPTE 75% color-bar test pattern into the logical HDMI buffer. */
void hdmi_pipeline_render_colorbar(
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h,
    const hdmi_hud_state_t *hud);

/* Render a dark status/diagnostic screen (used at boot or when camera is unavailable). */
void hdmi_pipeline_render_status_screen(
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h,
    const char *headline,
    const char *detail,
    const hdmi_hud_state_t *hud);

/* Composite the compact, flicker-free corner HUD onto an existing logical RGB565 frame. */
void hdmi_pipeline_draw_osd(
    uint16_t *dst_be,
    uint16_t dst_w,
    uint16_t dst_h,
    const hdmi_hud_state_t *hud);

#ifdef __cplusplus
}
#endif
