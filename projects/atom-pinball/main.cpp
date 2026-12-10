// SPDX-License-Identifier: MIT
#include <M5GFX.h>
#include <cstring>
#include "driver/gpio.h"
#include "eh_agent.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "hw_joystick.hpp"
#include "pinball_game.hpp"

static const char *TAG = "ATOM_PINBALL";

static M5GFX g_display;
static M5Canvas g_canvas(&g_display);
static AtomJoystickHW g_hw;
static PinballGame g_game;
static JoyInput g_last_input;
static volatile bool g_req_flip_rot = false;
static volatile bool g_req_reset_hi = false;

static int cmd_pinball(int argc, char **argv, eh_out_t *out) {
    if (argc >= 2 && strcmp(argv[1], "rotate") == 0) {
        g_req_flip_rot = true;
        eh_outf(out, "rotation toggle requested\n");
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "reset-best") == 0) {
        g_req_reset_hi = true;
        eh_outf(out, "high score reset requested\n");
        return 0;
    }
    PinballStats st = g_game.stats();
    const char *phase_str =
        st.phase == GamePhase::TITLE ? "title" :
        (st.phase == GamePhase::PLAYING ? "playing" : "game_over");
    eh_outf(out,
            "phase=%s score=%lu best=%lu balls=%d active=%d mult=%dx rot180=%d "
            "joy=%s raw_j1=(%u,%u) raw_j2=(%u,%u) bat=(%umV,%umV)\n",
            phase_str,
            (unsigned long)st.score,
            (unsigned long)st.high_score,
            st.balls_left,
            st.active_balls,
            st.multiplier,
            st.inverted_180 ? 1 : 0,
            st.joy_connected ? "ok" : "none",
            g_last_input.raw_j1x, g_last_input.raw_j1y,
            g_last_input.raw_j2x, g_last_input.raw_j2y,
            g_last_input.bat1_mv, g_last_input.bat2_mv);
    return 0;
}

static void pinball_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "Initializing AtomS3R display (M5GFX)...");
    g_display.init();
    g_display.setBrightness(220);

    g_hw.init();
    g_game.init(&g_hw);

    bool cur_rot = g_game.is_inverted_180();
    g_display.setRotation(cur_rot ? 2 : 0);

    g_canvas.setColorDepth(16);
    if (!g_canvas.createSprite(128, 128)) {
        ESP_LOGE(TAG, "Failed to allocate 128x128 sprite!");
        vTaskDelete(nullptr);
        return;
    }

    ESP_LOGI(TAG, "AtomS3R Neon Pinball running (128x128 @ 60fps)");

    int64_t prev_us = esp_timer_get_time();
    float recovery_hold_s = 0.0f;

    while (true) {
        int64_t now_us = esp_timer_get_time();
        float dt = (float)(now_us - prev_us) / 1000000.0f;
        prev_us = now_us;
        if (dt < 0.002f) dt = 0.002f;
        if (dt > 0.05f)  dt = 0.05f;
        uint32_t dt_ms = (uint32_t)(dt * 1000.0f);
        if (dt_ms < 1) dt_ms = 1;

        if (g_req_flip_rot) {
            g_req_flip_rot = false;
            g_game.toggle_rotation();
        }
        if (g_req_reset_hi) {
            g_req_reset_hi = false;
            g_game.reset_high_score();
        }

        bool inv = g_game.is_inverted_180();
        if (inv != cur_rot) {
            cur_rot = inv;
            g_display.setRotation(cur_rot ? 2 : 0);
        }

        JoyInput in;
        g_hw.poll(in, cur_rot, dt_ms);
        g_last_input = in;

        // Hold L + R + Screen Button for 2.5s to return to EspHub Bootloader
        if (in.btn_left && in.btn_right && in.btn_screen) {
            recovery_hold_s += dt;
            if (recovery_hold_s >= 2.5f) {
                ESP_LOGW(TAG, "Manual recovery combo -> entering EspHub Bootloader");
                eh_enter_bootloader();
                recovery_hold_s = 0.0f;
            }
        } else {
            recovery_hold_s = 0.0f;
        }

        g_game.update(in, dt);
        g_game.render(g_canvas, eh_connected());
        g_canvas.pushSprite(0, 0);

        // Target ~60 FPS (16ms frame) while yielding generously to Wi-Fi/MQTT
        int64_t spent_ms = (esp_timer_get_time() - now_us) / 1000LL;
        int delay_ms = 16 - (int)spent_ms;
        if (delay_ms < 2) delay_ms = 2;
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}

extern "C" void app_main(void) {
#ifndef BOOT_KEY_GPIO
    {
        gpio_config_t input = {};
        input.pin_bit_mask = 1ULL << GPIO_NUM_41;
        input.mode = GPIO_MODE_INPUT;
        input.pull_up_en = GPIO_PULLUP_ENABLE;
        input.pull_down_en = GPIO_PULLDOWN_DISABLE;
        input.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&input) == ESP_OK) {
            esp_rom_delay_us(30);
            bool held = (gpio_get_level(GPIO_NUM_41) == 0);
            for (unsigned i = 0; held && i < 5; ++i) {
                esp_rom_delay_us(10000);
                held = (gpio_get_level(GPIO_NUM_41) == 0);
            }
            gpio_reset_pin(GPIO_NUM_41);
            if (held && nvs_flash_init() == ESP_OK) {
                eh_enter_bootloader();
            }
        }
    }
#endif
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    eh_cmd_register("pinball", "Inspect or control AtomS3R Neon Pinball (status|rotate|reset-best)", cmd_pinball);

    // Pin 60 FPS game loop to Core 1 so Wi-Fi/EspHub MQTT runs smoothly on Core 0
    xTaskCreatePinnedToCore(pinball_task, "pinball", 12288, nullptr, 5, nullptr, 1);
}
