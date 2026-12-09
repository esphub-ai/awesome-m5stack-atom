// SPDX-License-Identifier: MIT
#include "cam_hdmi.h"
#include "hdmi_pipeline.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "M5AtomDisplay.h"
#include "driver/gpio.h"
#include "eh_agent.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "atoms3r_cam_hdmi";

/* Official M5Stack AtomS3R-CAM GPIO pinout (camera SCCB runs on I2C0; M5AtomDisplay uses I2C1 + SPI2) */
#define CAM_PIN_POWER_EN 18 /* Active-low camera LDO enable */
#define CAM_PIN_PWDN     -1
#define CAM_PIN_RESET    -1
#define CAM_PIN_XCLK     21
#define CAM_PIN_SIOD     12
#define CAM_PIN_SIOC     9
#define CAM_PIN_D0       3
#define CAM_PIN_D1       42
#define CAM_PIN_D2       46
#define CAM_PIN_D3       48
#define CAM_PIN_D4       4
#define CAM_PIN_D5       17
#define CAM_PIN_D6       11
#define CAM_PIN_D7       13
#define CAM_PIN_VSYNC    10
#define CAM_PIN_HREF     14
#define CAM_PIN_PCLK     40

#define VIDEO_TASK_STACK 8192
#define VIDEO_TASK_PRIO  5
#define VIDEO_TASK_CORE  1

struct desired_config_t {
    hdmi_mode_t mode;
    bool osd_enabled;
    bool colorbar_enabled;
    int vflip;
    int hmirror;
    bool reinit_hdmi;
    bool dirty;
};

static SemaphoreHandle_t s_state_mutex = nullptr;
static desired_config_t s_desired = {
    .mode = HDMI_MODE_HD,
    .osd_enabled = true,
    .colorbar_enabled = false,
    .vflip = 1,
    .hmirror = 0,
    .reinit_hdmi = false,
    .dirty = false,
};

static bool s_cam_ready = false;
static bool s_hdmi_ready = false;
static char s_sensor_name[24] = "UNKNOWN";
static hdmi_mode_t s_active_mode = HDMI_MODE_HD;
static bool s_active_osd = true;
static bool s_active_colorbar = false;
static int s_active_vflip = 1;
static int s_active_hmirror = 0;
static float s_fps = 0.0f;
static uint32_t s_frame_count = 0;

static M5AtomDisplay *s_display = nullptr;
static uint16_t *s_stage_buf = nullptr;

static const char *sensor_pid_name(uint16_t pid)
{
    switch (pid) {
    case GC0308_PID:
        return "GC0308";
    case OV3660_PID:
        return "OV3660";
    case OV2640_PID:
        return "OV2640";
    case GC032A_PID:
        return "GC032A";
    default:
        return "UNKNOWN";
    }
}

static framesize_t framesize_for_mode(hdmi_mode_t mode)
{
    return (mode == HDMI_MODE_HD) ? FRAMESIZE_VGA : FRAMESIZE_QVGA;
}

static esp_err_t init_camera(hdmi_mode_t mode)
{
    /* Enable camera sensor LDO rail (GPIO 18 active-low) */
    gpio_reset_pin((gpio_num_t)CAM_PIN_POWER_EN);
    gpio_set_direction((gpio_num_t)CAM_PIN_POWER_EN, GPIO_MODE_OUTPUT);
    gpio_set_pull_mode((gpio_num_t)CAM_PIN_POWER_EN, GPIO_PULLDOWN_ONLY);
    gpio_set_level((gpio_num_t)CAM_PIN_POWER_EN, 0);
    vTaskDelay(pdMS_TO_TICKS(200));

    camera_config_t config = {};
    config.pin_pwdn = CAM_PIN_PWDN;
    config.pin_reset = CAM_PIN_RESET;
    config.pin_xclk = CAM_PIN_XCLK;
    config.pin_sccb_sda = CAM_PIN_SIOD;
    config.pin_sccb_scl = CAM_PIN_SIOC;
    config.pin_d7 = CAM_PIN_D7;
    config.pin_d6 = CAM_PIN_D6;
    config.pin_d5 = CAM_PIN_D5;
    config.pin_d4 = CAM_PIN_D4;
    config.pin_d3 = CAM_PIN_D3;
    config.pin_d2 = CAM_PIN_D2;
    config.pin_d1 = CAM_PIN_D1;
    config.pin_d0 = CAM_PIN_D0;
    config.pin_vsync = CAM_PIN_VSYNC;
    config.pin_href = CAM_PIN_HREF;
    config.pin_pclk = CAM_PIN_PCLK;
    config.xclk_freq_hz = 20000000;
    config.ledc_timer = LEDC_TIMER_0;
    config.ledc_channel = LEDC_CHANNEL_0;
    config.pixel_format = PIXFORMAT_RGB565;
    config.frame_size = framesize_for_mode(mode);
    config.jpeg_quality = 14;
    config.fb_count = 2;
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_camera_init failed: %s", esp_err_to_name(err));
        return err;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        snprintf(s_sensor_name, sizeof(s_sensor_name), "%s", sensor_pid_name(s->id.PID));
        s->set_vflip(s, s_active_vflip);
        if (s->id.PID == OV3660_PID) {
            s->set_brightness(s, 1);
            s->set_saturation(s, -2);
        } else if (s->id.PID == GC0308_PID) {
            s->set_hmirror(s, s_active_hmirror);
        }
        ESP_LOGI(TAG, "Camera ready: sensor=%s (PID=0x%04x)", s_sensor_name, s->id.PID);
    }

    s_cam_ready = true;
    return ESP_OK;
}

static bool init_hdmi_display(hdmi_mode_t mode, bool force_reinit)
{
    const hdmi_mode_spec_t *spec = hdmi_mode_spec(mode);

    if (!s_display) {
        M5AtomDisplay::config_t cfg;
        cfg.logical_width = spec->logical_w;
        cfg.logical_height = spec->logical_h;
        cfg.refresh_rate = (float)HDMI_OUTPUT_HZ;
        cfg.output_width = HDMI_OUTPUT_WIDTH;
        cfg.output_height = HDMI_OUTPUT_HEIGHT;
        cfg.scale_w = spec->scale;
        cfg.scale_h = spec->scale;
        cfg.pixel_clock = HDMI_PIXEL_CLOCK_HZ;
        s_display = new M5AtomDisplay(cfg);
        if (!s_display) {
            ESP_LOGE(TAG, "Failed to allocate M5AtomDisplay");
            return false;
        }
    }

    if (force_reinit && s_hdmi_ready) {
        auto *panel = static_cast<lgfx::Panel_M5HDMI *>(s_display->getPanel());
        if (panel) {
            ESP_LOGI(TAG, "Re-initializing Atomic Display Base HDMI transmitter");
            if (!panel->init(true)) {
                ESP_LOGW(TAG, "HDMI reinit failed");
                s_hdmi_ready = false;
                return false;
            }
            panel->setResolution(
                spec->logical_w,
                spec->logical_h,
                (float)HDMI_OUTPUT_HZ,
                HDMI_OUTPUT_WIDTH,
                HDMI_OUTPUT_HEIGHT,
                spec->scale,
                spec->scale,
                HDMI_PIXEL_CLOCK_HZ);
            s_display->setColorDepth(16);
            s_display->setRotation(0);
            return true;
        }
    }

    for (int attempt = 1; attempt <= 3; ++attempt) {
        ESP_LOGI(
            TAG,
            "Initializing Atomic Display Base (%ux%u x%u -> %dx%d@%dHz, attempt %d/3)",
            spec->logical_w,
            spec->logical_h,
            spec->scale,
            HDMI_OUTPUT_WIDTH,
            HDMI_OUTPUT_HEIGHT,
            HDMI_OUTPUT_HZ,
            attempt);
        if (s_display->init()) {
            if (s_display->width() != spec->logical_w || s_display->height() != spec->logical_h) {
                auto *panel = static_cast<lgfx::Panel_M5HDMI *>(s_display->getPanel());
                if (panel) {
                    panel->setResolution(
                        spec->logical_w,
                        spec->logical_h,
                        (float)HDMI_OUTPUT_HZ,
                        HDMI_OUTPUT_WIDTH,
                        HDMI_OUTPUT_HEIGHT,
                        spec->scale,
                        spec->scale,
                        HDMI_PIXEL_CLOCK_HZ);
                }
            }
            s_display->setColorDepth(16);
            s_display->setRotation(0);
            s_hdmi_ready = true;
            ESP_LOGI(
                TAG,
                "Atomic Display Base ready (logical=%dx%d, HDMI=%dx%d@%dHz)",
                (int)s_display->width(),
                (int)s_display->height(),
                HDMI_OUTPUT_WIDTH,
                HDMI_OUTPUT_HEIGHT,
                HDMI_OUTPUT_HZ);
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    ESP_LOGW(TAG, "Atomic Display Base not detected on I2C1(38/39) + SPI2(5/6/7/8)");
    s_hdmi_ready = false;
    return false;
}

static void push_stage_frame(uint16_t w, uint16_t h)
{
    if (!s_display || !s_hdmi_ready || !s_stage_buf) {
        return;
    }
    s_display->startWrite();
    s_display->pushImage(0, 0, w, h, reinterpret_cast<const lgfx::swap565_t *>(s_stage_buf));
    s_display->endWrite();
}

static hdmi_hud_state_t make_hud_state(void)
{
    hdmi_hud_state_t hud = {};
    hud.sensor_name = s_sensor_name;
    hud.mode = s_active_mode;
    hud.fps = s_fps;
    hud.frame_count = s_frame_count;
    hud.camera_ready = s_cam_ready;
    hud.hdmi_ready = s_hdmi_ready;
    hud.osd_enabled = s_active_osd;
    hud.colorbar_enabled = s_active_colorbar;
    hud.vflip = s_active_vflip;
    hud.hmirror = s_active_hmirror;
    return hud;
}

static void apply_pending_config(void)
{
    desired_config_t req;
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    if (!s_desired.dirty) {
        xSemaphoreGive(s_state_mutex);
        return;
    }
    req = s_desired;
    s_desired.dirty = false;
    s_desired.reinit_hdmi = false;
    xSemaphoreGive(s_state_mutex);

    const hdmi_mode_spec_t *old_spec = hdmi_mode_spec(s_active_mode);
    const hdmi_mode_spec_t *new_spec = hdmi_mode_spec(req.mode);
    bool mode_changed = (req.mode != s_active_mode);

    if (req.reinit_hdmi) {
        init_hdmi_display(req.mode, true);
    }

    if (mode_changed) {
        if (s_cam_ready) {
            framesize_t old_fs = framesize_for_mode(s_active_mode);
            framesize_t new_fs = framesize_for_mode(req.mode);
            if (old_fs != new_fs) {
                sensor_t *s = esp_camera_sensor_get();
                if (s && s->set_framesize) {
                    s->set_framesize(s, new_fs);
                    /* Discard up to 2 buffered frames captured at the previous resolution */
                    for (int i = 0; i < 2; ++i) {
                        camera_fb_t *stale = esp_camera_fb_get();
                        if (stale) {
                            esp_camera_fb_return(stale);
                        }
                    }
                }
            }
        }
        if (s_hdmi_ready && s_display &&
            (old_spec->logical_w != new_spec->logical_w || old_spec->logical_h != new_spec->logical_h)) {
            auto *panel = static_cast<lgfx::Panel_M5HDMI *>(s_display->getPanel());
            if (panel) {
                panel->setResolution(
                    new_spec->logical_w,
                    new_spec->logical_h,
                    (float)HDMI_OUTPUT_HZ,
                    HDMI_OUTPUT_WIDTH,
                    HDMI_OUTPUT_HEIGHT,
                    new_spec->scale,
                    new_spec->scale,
                    HDMI_PIXEL_CLOCK_HZ);
                s_display->setColorDepth(16);
                s_display->setRotation(0);
            }
        }
        s_active_mode = req.mode;
        ESP_LOGI(TAG, "Switched HDMI mode to %s (%s)", new_spec->name, new_spec->label);
    }

    if (s_cam_ready && (req.vflip != s_active_vflip || req.hmirror != s_active_hmirror)) {
        sensor_t *s = esp_camera_sensor_get();
        if (s) {
            if (s->set_vflip) {
                s->set_vflip(s, req.vflip);
            }
            if (s->set_hmirror) {
                s->set_hmirror(s, req.hmirror);
            }
        }
    }

    s_active_vflip = req.vflip;
    s_active_hmirror = req.hmirror;
    s_active_osd = req.osd_enabled;
    s_active_colorbar = req.colorbar_enabled;
}

static void video_task(void *arg)
{
    (void)arg;

    s_stage_buf = static_cast<uint16_t *>(
        heap_caps_malloc(
            (size_t)HDMI_MAX_LOGICAL_W * (size_t)HDMI_MAX_LOGICAL_H * sizeof(uint16_t),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!s_stage_buf) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM staging buffer");
        vTaskDelete(nullptr);
        return;
    }

    /* Power on and initialize camera first (I2C0), then wait briefly and bring up HDMI (I2C1 + SPI2). */
    init_camera(s_active_mode);
    vTaskDelay(pdMS_TO_TICKS(250));
    init_hdmi_display(s_active_mode, false);

    if (s_hdmi_ready) {
        const hdmi_mode_spec_t *spec = hdmi_mode_spec(s_active_mode);
        hdmi_hud_state_t hud = make_hud_state();
        hdmi_pipeline_render_status_screen(
            s_stage_buf,
            spec->logical_w,
            spec->logical_h,
            s_cam_ready ? "CAMERA LINK ACTIVE - STARTING LIVE HDMI" : "CAMERA INIT FAILED",
            s_cam_ready ? "720P60 OUTPUT VIA ATOMIC DISPLAY BASE" : "CHECK GC0308 / OV3660 RAIL ON GPIO18",
            &hud);
        push_stage_frame(spec->logical_w, spec->logical_h);
        vTaskDelay(pdMS_TO_TICKS(600));
    }

    int64_t fps_window_start = esp_timer_get_time();
    uint32_t fps_window_frames = 0;
    int64_t last_hdmi_retry_us = esp_timer_get_time();
    int64_t last_static_redraw_us = 0;
    bool static_dirty = true;

    for (;;) {
        bool was_colorbar = s_active_colorbar;
        bool was_osd = s_active_osd;
        hdmi_mode_t was_mode = s_active_mode;

        apply_pending_config();
        if (was_colorbar != s_active_colorbar || was_osd != s_active_osd || was_mode != s_active_mode) {
            static_dirty = true;
        }

        if (!s_hdmi_ready) {
            int64_t now = esp_timer_get_time();
            if (now - last_hdmi_retry_us >= 5000000LL) {
                last_hdmi_retry_us = now;
                if (init_hdmi_display(s_active_mode, false)) {
                    static_dirty = true;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        const hdmi_mode_spec_t *spec = hdmi_mode_spec(s_active_mode);

        if (s_active_colorbar) {
            int64_t now = esp_timer_get_time();
            if (static_dirty || (now - last_static_redraw_us) >= 1000000LL) {
                hdmi_hud_state_t hud = make_hud_state();
                hdmi_pipeline_render_colorbar(s_stage_buf, spec->logical_w, spec->logical_h, &hud);
                push_stage_frame(spec->logical_w, spec->logical_h);
                last_static_redraw_us = now;
                static_dirty = false;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        if (!s_cam_ready) {
            int64_t now = esp_timer_get_time();
            if (static_dirty || (now - last_static_redraw_us) >= 2000000LL) {
                hdmi_hud_state_t hud = make_hud_state();
                hdmi_pipeline_render_status_screen(
                    s_stage_buf,
                    spec->logical_w,
                    spec->logical_h,
                    "CAMERA NOT AVAILABLE",
                    "USE 'HDMI COLORBAR ON' TO TEST MONITOR SIGNAL",
                    &hud);
                push_stage_frame(spec->logical_w, spec->logical_h);
                last_static_redraw_us = now;
                static_dirty = false;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        bool ok = hdmi_pipeline_process_frame(
            reinterpret_cast<const uint16_t *>(fb->buf),
            static_cast<uint16_t>(fb->width),
            static_cast<uint16_t>(fb->height),
            s_active_mode,
            s_stage_buf,
            spec->logical_w,
            spec->logical_h);
        /* Return camera DMA buffer immediately so Core 0 captures the next frame while Core 1 pushes SPI */
        esp_camera_fb_return(fb);

        if (!ok) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        if (s_active_osd) {
            hdmi_hud_state_t hud = make_hud_state();
            hdmi_pipeline_draw_osd(s_stage_buf, spec->logical_w, spec->logical_h, &hud);
        }

        push_stage_frame(spec->logical_w, spec->logical_h);

        s_frame_count++;
        fps_window_frames++;
        int64_t now = esp_timer_get_time();
        int64_t dt = now - fps_window_start;
        if (dt >= 1000000LL) {
            s_fps = (float)((double)fps_window_frames * 1000000.0 / (double)dt);
            fps_window_frames = 0;
            fps_window_start = now;
        }
        vTaskDelay(1);
    }
}

static int parse_bool_arg(const char *arg, bool *out)
{
    if (strcmp(arg, "on") == 0 || strcmp(arg, "1") == 0 || strcmp(arg, "true") == 0) {
        *out = true;
        return 0;
    }
    if (strcmp(arg, "off") == 0 || strcmp(arg, "0") == 0 || strcmp(arg, "false") == 0) {
        *out = false;
        return 0;
    }
    return -1;
}

static int cmd_hdmi(int argc, char **argv, eh_out_t *out)
{
    if (argc < 2 || strcmp(argv[1], "status") == 0) {
        const hdmi_mode_spec_t *spec = hdmi_mode_spec(s_active_mode);
        eh_outf(
            out,
            "{\"board\":\"m5stack/atoms3r-cam\",\"hdmi_ready\":%s,\"camera_ready\":%s,"
            "\"sensor\":\"%s\",\"mode\":\"%s\",\"logical\":\"%ux%u\",\"scale\":%u,"
            "\"output\":\"%dx%d@%dHz\",\"osd\":%s,\"colorbar\":%s,"
            "\"vflip\":%d,\"hmirror\":%d,\"fps\":%.1f,\"frames\":%" PRIu32 ","
            "\"free_psram\":%zu,\"free_heap\":%zu}\n",
            s_hdmi_ready ? "true" : "false",
            s_cam_ready ? "true" : "false",
            s_sensor_name,
            spec->name,
            spec->logical_w,
            spec->logical_h,
            spec->scale,
            HDMI_OUTPUT_WIDTH,
            HDMI_OUTPUT_HEIGHT,
            HDMI_OUTPUT_HZ,
            s_active_osd ? "true" : "false",
            s_active_colorbar ? "true" : "false",
            s_active_vflip,
            s_active_hmirror,
            (double)s_fps,
            s_frame_count,
            heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
            (size_t)esp_get_free_heap_size());
        return 0;
    }

    if (strcmp(argv[1], "mode") == 0 && argc >= 3) {
        hdmi_mode_t m;
        if (!hdmi_mode_from_name(argv[2], &m)) {
            eh_outf(out, "usage: hdmi mode <hd|fast|full>\n");
            return 1;
        }
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_desired.mode = m;
        s_desired.dirty = true;
        xSemaphoreGive(s_state_mutex);
        eh_outf(out, "mode=%s (%s)\n", hdmi_mode_spec(m)->name, hdmi_mode_spec(m)->label);
        return 0;
    }

    if (strcmp(argv[1], "osd") == 0 && argc >= 3) {
        bool val = false;
        if (parse_bool_arg(argv[2], &val) != 0) {
            eh_outf(out, "usage: hdmi osd <on|off>\n");
            return 1;
        }
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_desired.osd_enabled = val;
        s_desired.dirty = true;
        xSemaphoreGive(s_state_mutex);
        eh_outf(out, "osd=%s\n", val ? "on" : "off");
        return 0;
    }

    if (strcmp(argv[1], "colorbar") == 0 && argc >= 3) {
        bool val = false;
        if (parse_bool_arg(argv[2], &val) != 0) {
            eh_outf(out, "usage: hdmi colorbar <on|off>\n");
            return 1;
        }
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_desired.colorbar_enabled = val;
        s_desired.dirty = true;
        xSemaphoreGive(s_state_mutex);
        eh_outf(out, "colorbar=%s\n", val ? "on" : "off");
        return 0;
    }

    if (strcmp(argv[1], "flip") == 0 && argc >= 3) {
        bool val = false;
        if (parse_bool_arg(argv[2], &val) != 0) {
            eh_outf(out, "usage: hdmi flip <0|1>\n");
            return 1;
        }
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_desired.vflip = val ? 1 : 0;
        s_desired.dirty = true;
        xSemaphoreGive(s_state_mutex);
        eh_outf(out, "vflip=%d\n", val ? 1 : 0);
        return 0;
    }

    if (strcmp(argv[1], "mirror") == 0 && argc >= 3) {
        bool val = false;
        if (parse_bool_arg(argv[2], &val) != 0) {
            eh_outf(out, "usage: hdmi mirror <0|1>\n");
            return 1;
        }
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_desired.hmirror = val ? 1 : 0;
        s_desired.dirty = true;
        xSemaphoreGive(s_state_mutex);
        eh_outf(out, "hmirror=%d\n", val ? 1 : 0);
        return 0;
    }

    if (strcmp(argv[1], "reinit") == 0) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_desired.reinit_hdmi = true;
        s_desired.dirty = true;
        xSemaphoreGive(s_state_mutex);
        eh_outf(out, "hdmi reinit queued\n");
        return 0;
    }

    eh_outf(out, "usage: hdmi [status|mode <hd|fast|full>|osd <on|off>|colorbar <on|off>|flip <0|1>|mirror <0|1>|reinit]\n");
    return 1;
}

extern "C" void atoms3r_cam_hdmi_start(void)
{
    s_state_mutex = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(eh_cmd_register(
        "hdmi",
        "HDMI camera output control (status, mode, osd, colorbar, flip, mirror, reinit)",
        cmd_hdmi));

    xTaskCreatePinnedToCore(
        video_task,
        "cam_hdmi",
        VIDEO_TASK_STACK,
        nullptr,
        VIDEO_TASK_PRIO,
        nullptr,
        VIDEO_TASK_CORE);
}
