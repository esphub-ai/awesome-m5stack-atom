#include "remote_app.hpp"

#include <M5GFX.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "eh_agent.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble_central.hpp"
#include "ble_proto.hpp"
#include "hw_joystick.hpp"

namespace {

static const char *TAG = "SC_REMOTE";

static M5GFX g_display;
static M5Canvas g_canvas(&g_display);
static AtomJoystickHW g_hw;
static remote::BleCentralClient g_ble;

static volatile bool g_req_rotate = false;
static bool g_inverted_180 = false;
static bool g_manual_mode = false;
static uint8_t g_local_expr = grok_ble::EXPR_IDLE;
static JoyInput g_last_in;

static int cmd_remote(int argc, char **argv, eh_out_t *out) {
    if (argc >= 2) {
        if (strcmp(argv[1], "rotate") == 0) {
            g_req_rotate = true;
            eh_outf(out, "rotation toggle requested\n");
            return 0;
        }
        if (strcmp(argv[1], "bootloader") == 0) {
            eh_outf(out, "entering EspHub Bootloader...\n");
            eh_enter_bootloader();
            return 0;
        }
    }
    const char *st = "INIT";
    switch (g_ble.state()) {
        case remote::BleState::SCANNING:    st = "SCANNING"; break;
        case remote::BleState::CONNECTING:  st = "CONNECTING"; break;
        case remote::BleState::DISCOVERING: st = "DISCOVERING"; break;
        case remote::BleState::READY:       st = "READY"; break;
        default: break;
    }
    eh_outf(out, "ble=%s rssi=%d expr=%s manual=%d joy=%d bat=(%umV,%umV)\n",
            st, (int)g_ble.last_rssi(), grok_ble::expression_name(g_local_expr),
            g_manual_mode ? 1 : 0, g_last_in.connected ? 1 : 0,
            g_last_in.bat1_mv, g_last_in.bat2_mv);
    return 0;
}

static uint16_t expr_accent_565(uint8_t expr) {
    switch (expr) {
        case grok_ble::EXPR_HAPPY:     return 0xFD40; // tangerine
        case grok_ble::EXPR_WORKING:   return 0x92DF; // violet
        case grok_ble::EXPR_THINKING:  return 0xCE79; // crisp silver
        case grok_ble::EXPR_CELEBRATE: return 0xF973; // hot pink
        case grok_ble::EXPR_SURPRISED: return 0x671F; // sky cyan
        case grok_ble::EXPR_ALERT:     return 0xF927; // alert red
        case grok_ble::EXPR_NOTIFY:    return 0x143F; // notify blue
        case grok_ble::EXPR_SLEEPING:  return 0x8B9F; // lavender
        default:                       return 0xFFFF; // crisp grok white
    }
}

static void draw_mini_grok_eyes(M5Canvas &c, uint8_t expr, float gx, float gy, bool wink_l, bool wink_r, uint16_t accent) {
    int cx = 64 + (int)(gx * 7.0f);
    int cy = 47 + (int)(-gy * 5.0f);
    if (expr == grok_ble::EXPR_THINKING) {
        c.fillCircle(42, 48, 6, TFT_WHITE);
        c.fillCircle(64, 46, 8, TFT_WHITE);
        c.fillCircle(86, 48, 6, TFT_WHITE);
        return;
    }
    if (expr == grok_ble::EXPR_ALERT) {
        c.fillRoundRect(59, 24, 10, 30, 5, accent);
        c.fillCircle(64, 63, 6, accent);
        return;
    }
    // Solid Grok Bot body circle + high-contrast eyes
    c.fillCircle(64, 48, 25, accent);
    uint16_t eye_col = (expr == grok_ble::EXPR_IDLE) ? TFT_BLACK : TFT_WHITE;
    int lx = cx - 8;
    int rx = cx + 8;

    auto draw_eye = [&](int ex, int ey, bool closed) {
        if (closed || expr == grok_ble::EXPR_SLEEPING) {
            c.fillRoundRect(ex - 5, ey - 1, 10, 3, 1, eye_col);
            return;
        }
        if (expr == grok_ble::EXPR_HAPPY || expr == grok_ble::EXPR_CELEBRATE) {
            c.fillCircle(ex, ey + 1, 5, eye_col);
            c.fillCircle(ex, ey + 4, 4, accent);
            return;
        }
        int ew = (expr == grok_ble::EXPR_SURPRISED) ? 7 : 5;
        int eh = (expr == grok_ble::EXPR_SURPRISED) ? 14 : 11;
        c.fillRoundRect(ex - ew / 2, ey - eh / 2, ew, eh, ew / 2, eye_col);
    };
    draw_eye(lx, cy - 2, wink_l);
    draw_eye(rx, cy - 2, wink_r);
    if (expr == grok_ble::EXPR_NOTIFY) {
        c.fillCircle(83, 30, 7, c.color565(7, 10, 18));
        c.fillCircle(83, 30, 5, c.color565(30, 139, 240));
    }
}

static void render_hud(const JoyInput &in, const grok_ble::StatusPacket &st, bool has_st,
                       bool wink_l, bool wink_r, float t_s) {
    g_canvas.fillScreen(g_canvas.color565(7, 10, 18));

    remote::BleState bs = g_ble.state();
    bool ready = (bs == remote::BleState::READY);
    uint8_t shown_expr = (ready && has_st && st.expr_id < grok_ble::EXPR_COUNT) ? st.expr_id : g_local_expr;
    uint16_t accent = expr_accent_565(shown_expr);

    // Top status bar
    g_canvas.fillRect(0, 0, 128, 16, g_canvas.color565(14, 20, 34));
    g_canvas.setTextSize(1);
    g_canvas.setTextDatum(TL_DATUM);
    if (ready) {
        g_canvas.fillCircle(8, 8, 3, g_canvas.color565(56, 220, 255));
        g_canvas.setTextColor(g_canvas.color565(160, 240, 255));
        g_canvas.drawString("LINKED", 15, 4);
    } else {
        uint8_t pulse = (uint8_t)(120 + 120 * sinf(t_s * 5.0f));
        g_canvas.fillCircle(8, 8, 3, g_canvas.color565(pulse, (uint8_t)(pulse * 0.7f), 20));
        g_canvas.setTextColor(g_canvas.color565(255, 200, 90));
        g_canvas.drawString(bs == remote::BleState::SCANNING ? "SCAN..." : "CONN...", 15, 4);
    }

    // Mode badge + Wi-Fi dot
    g_canvas.setTextDatum(TR_DATUM);
    g_canvas.setTextColor(g_manual_mode ? g_canvas.color565(255, 195, 70) : g_canvas.color565(120, 210, 150));
    g_canvas.drawString(g_manual_mode ? "MAN" : "AUTO", 114, 4);
    g_canvas.fillCircle(122, 8, 3, eh_connected() ? g_canvas.color565(60, 220, 120) : g_canvas.color565(70, 75, 90));

    // Mini Grok face preview
    draw_mini_grok_eyes(g_canvas, shown_expr, in.right_x, in.right_y, wink_l, wink_r, accent);

    // Expression banner
    g_canvas.setTextDatum(MC_DATUM);
    g_canvas.setTextColor(accent);
    g_canvas.drawString(grok_ble::expression_name(shown_expr), 64, 84);

    // Dual analog stick indicators at bottom
    auto draw_stick = [&](int sx, int sy, float x, float y, bool btn, bool click, const char *lbl) {
        g_canvas.drawCircle(sx, sy, 13, btn ? accent : g_canvas.color565(48, 60, 84));
        g_canvas.drawFastHLine(sx - 4, sy, 9, g_canvas.color565(30, 40, 58));
        g_canvas.drawFastVLine(sx, sy - 4, 9, g_canvas.color565(30, 40, 58));
        int px = sx + (int)(x * 9.0f);
        int py = sy + (int)(-y * 9.0f);
        g_canvas.fillCircle(px, py, click ? 4 : 3, click ? TFT_YELLOW : accent);
        g_canvas.setTextDatum(MC_DATUM);
        g_canvas.setTextColor(g_canvas.color565(135, 150, 175));
        g_canvas.drawString(lbl, sx, sy + 18);
    };

    draw_stick(24, 105, in.left_x, in.left_y, in.btn_left, in.btn_left_stick, "NECK");
    draw_stick(104, 105, in.right_x, in.right_y, in.btn_right, in.btn_right_stick, "GAZE");

    // Center telemetry (yaw/pitch or joystick warning)
    g_canvas.setTextDatum(MC_DATUM);
    if (!in.connected) {
        g_canvas.setTextColor(g_canvas.color565(255, 110, 90));
        g_canvas.drawString("JOY OFF", 64, 104);
    } else if (ready && has_st) {
        char buf[24];
        snprintf(buf, sizeof(buf), "Y:%d", (int)st.yaw_deg);
        g_canvas.setTextColor(g_canvas.color565(170, 195, 220));
        g_canvas.drawString(buf, 64, 100);
        snprintf(buf, sizeof(buf), "P:%d", (int)st.pitch_deg);
        g_canvas.drawString(buf, 64, 111);
    } else {
        g_canvas.setTextColor(g_canvas.color565(110, 125, 145));
        g_canvas.drawString("L/R:EXP", 64, 100);
        g_canvas.drawString("L3/R3", 64, 111);
    }

    g_canvas.pushSprite(0, 0);
}

static void remote_task(void *arg) {
    (void)arg;
    g_display.init();
    g_display.setBrightness(220);
    g_display.setRotation(0);

    g_canvas.setColorDepth(16);
    if (!g_canvas.createSprite(128, 128)) {
        ESP_LOGE(TAG, "Failed to allocate 128x128 canvas!");
        vTaskDelete(nullptr);
        return;
    }

    g_hw.init();
    g_ble.init();

    ESP_LOGI(TAG, "AtomS3R StackChan BLE Remote running");

    int64_t prev_us = esp_timer_get_time();
    int64_t last_tx_us = 0;
    float time_s = 0.0f;

    // Button hold / short-press timers
    float l_hold_s = 0.0f;
    float r_hold_s = 0.0f;
    float scr_hold_s = 0.0f;
    bool l_wink_active = false;
    bool r_wink_active = false;
    bool scr_long_fired = false;
    bool prev_l3 = false;
    bool prev_r3 = false;
    float rot_hold_s = 0.0f;
    bool rot_fired = false;
    float boot_hold_s = 0.0f;

    uint8_t pkt_seq = 0;
    uint8_t action_seq = 0;
    uint8_t pending_action = grok_ble::ACT_NONE;
    uint8_t pending_expr = 0xFF;

    while (true) {
        int64_t now_us = esp_timer_get_time();
        float dt = (float)(now_us - prev_us) / 1000000.0f;
        prev_us = now_us;
        if (dt < 0.002f) dt = 0.002f;
        if (dt > 0.05f)  dt = 0.05f;
        time_s += dt;
        uint32_t dt_ms = std::max<uint32_t>(1, (uint32_t)(dt * 1000.0f));

        if (g_req_rotate) {
            g_req_rotate = false;
            g_inverted_180 = !g_inverted_180;
            g_display.setRotation(g_inverted_180 ? 2 : 0);
        }

        JoyInput in;
        g_hw.poll(in, g_inverted_180, dt_ms);
        g_last_in = in;

        // Hold L + R + Screen Button for 2.5s -> EspHub Bootloader
        if (in.btn_left && in.btn_right && in.btn_screen) {
            boot_hold_s += dt;
            if (boot_hold_s >= 2.5f) {
                g_hw.play_sfx(SFX_LAUNCH);
                eh_enter_bootloader();
                boot_hold_s = 0.0f;
            }
        } else {
            boot_hold_s = 0.0f;
        }

        // Hold L3 + R3 for 0.8s -> flip 180° orientation
        if (in.btn_left_stick && in.btn_right_stick) {
            rot_hold_s += dt;
            if (rot_hold_s >= 0.8f && !rot_fired) {
                rot_fired = true;
                g_inverted_180 = !g_inverted_180;
                g_display.setRotation(g_inverted_180 ? 2 : 0);
                g_hw.play_sfx(SFX_LANE);
            }
        } else {
            rot_hold_s = 0.0f;
            rot_fired = false;
        }

        bool immediate_tx = false;

        // Left Shoulder (L): short press = Prev Expr; hold >= 0.32s = Left Protective Wink
        if (in.btn_left) {
            l_hold_s += dt;
            if (l_hold_s >= 0.32f && !l_wink_active) {
                l_wink_active = true;
                g_hw.flash_led(0, 255, 80, 190, 0.30f);
                g_hw.play_sfx(SFX_FLIPPER);
                immediate_tx = true;
            }
        } else {
            if (l_hold_s > 0.01f && !l_wink_active && !in.btn_right && !in.btn_screen) {
                g_local_expr = (uint8_t)((g_local_expr + grok_ble::EXPR_COUNT - 1u) % grok_ble::EXPR_COUNT);
                pending_action = grok_ble::ACT_EXPR_PREV;
                pending_expr = 0xFF;
                action_seq++;
                g_hw.flash_led(0, 50, 210, 255, 0.18f);
                g_hw.play_sfx(SFX_BUMPER, g_local_expr);
                immediate_tx = true;
            } else if (l_wink_active) {
                immediate_tx = true;
            }
            l_hold_s = 0.0f;
            l_wink_active = false;
        }

        // Right Shoulder (R): short press = Next Expr; hold >= 0.32s = Right Protective Wink
        if (in.btn_right) {
            r_hold_s += dt;
            if (r_hold_s >= 0.32f && !r_wink_active) {
                r_wink_active = true;
                g_hw.flash_led(1, 255, 80, 190, 0.30f);
                g_hw.play_sfx(SFX_FLIPPER);
                immediate_tx = true;
            }
        } else {
            if (r_hold_s > 0.01f && !r_wink_active && !in.btn_left && !in.btn_screen) {
                g_local_expr = (uint8_t)((g_local_expr + 1u) % grok_ble::EXPR_COUNT);
                pending_action = grok_ble::ACT_EXPR_NEXT;
                pending_expr = 0xFF;
                action_seq++;
                g_hw.flash_led(1, 255, 190, 50, 0.18f);
                g_hw.play_sfx(SFX_BUMPER, g_local_expr);
                immediate_tx = true;
            } else if (r_wink_active) {
                immediate_tx = true;
            }
            r_hold_s = 0.0f;
            r_wink_active = false;
        }

        // L3 rising edge -> Nod!
        bool l3_pressed = in.btn_left_stick && !prev_l3;
        bool r3_pressed = in.btn_right_stick && !prev_r3;
        prev_l3 = in.btn_left_stick;
        prev_r3 = in.btn_right_stick;

        if (l3_pressed && !in.btn_right_stick) {
            pending_action = grok_ble::ACT_NOD;
            pending_expr = 0xFF;
            action_seq++;
            g_hw.flash_led(0, 60, 240, 130, 0.25f);
            g_hw.play_sfx(SFX_TARGET);
            immediate_tx = true;
        }

        // R3 rising edge -> Bounce / Happy Wiggle!
        if (r3_pressed && !in.btn_left_stick) {
            pending_action = grok_ble::ACT_BOUNCE_WIGGLE;
            pending_expr = 0xFF;
            action_seq++;
            g_hw.flash_led(0, 255, 120, 220, 0.35f);
            g_hw.flash_led(1, 80, 220, 255, 0.35f);
            g_hw.play_sfx(SFX_LAUNCH);
            immediate_tx = true;
        }

        // Screen Center Button: short press = Blink + Center Home; long press (>=0.6s) = toggle Auto/Manual
        if (in.btn_screen) {
            scr_hold_s += dt;
            if (scr_hold_s >= 0.60f && !scr_long_fired && !in.btn_left && !in.btn_right) {
                scr_long_fired = true;
                g_manual_mode = !g_manual_mode;
                g_hw.flash_led(0, 255, 180, 40, 0.25f);
                g_hw.flash_led(1, 255, 180, 40, 0.25f);
                g_hw.play_sfx(SFX_LANE);
                immediate_tx = true;
            }
        } else {
            if (scr_hold_s > 0.01f && !scr_long_fired && !in.btn_left && !in.btn_right) {
                pending_action = grok_ble::ACT_CENTER_HOME;
                pending_expr = 0xFF;
                action_seq++;
                g_hw.flash_led(0, 120, 220, 255, 0.18f);
                g_hw.flash_led(1, 120, 220, 255, 0.18f);
                g_hw.play_sfx(SFX_SLING);
                immediate_tx = true;
            }
            scr_hold_s = 0.0f;
            scr_long_fired = false;
        }

        // Keep protective wink LED lit while held
        if (l_wink_active) g_hw.flash_led(0, 255, 80, 190, 0.10f);
        if (r_wink_active) g_hw.flash_led(1, 255, 80, 190, 0.10f);

        // Sync local expression from StackChan notifications
        grok_ble::StatusPacket st = {};
        bool has_st = g_ble.get_status(st);
        if (has_st && st.expr_id < grok_ble::EXPR_COUNT) {
            g_local_expr = st.expr_id;
        }

        // Transmit BLE control packet at ~33 Hz or immediately on button events
        if (g_ble.is_ready() && (immediate_tx || (now_us - last_tx_us) >= 30000LL)) {
            last_tx_us = now_us;
            grok_ble::CtrlPacket pkt = {};
            pkt.seq = ++pkt_seq;
            pkt.pan_x = (int8_t)std::clamp((int)lroundf(in.left_x * 100.0f), -100, 100);
            pkt.tilt_y = (int8_t)std::clamp((int)lroundf(in.left_y * 100.0f), -100, 100);
            pkt.gaze_x = (int8_t)std::clamp((int)lroundf(in.right_x * 100.0f), -100, 100);
            pkt.gaze_y = (int8_t)std::clamp((int)lroundf(in.right_y * 100.0f), -100, 100);
            pkt.buttons = (l_wink_active ? grok_ble::BTN_WINK_LEFT : 0) |
                          (r_wink_active ? grok_ble::BTN_WINK_RIGHT : 0) |
                          (g_manual_mode ? grok_ble::BTN_MANUAL_MODE : 0) |
                          (in.btn_left_stick ? grok_ble::BTN_L3_HELD : 0) |
                          (in.btn_right_stick ? grok_ble::BTN_R3_HELD : 0);
            pkt.expr_cmd = pending_expr;
            pkt.action_cmd = pending_action;
            pkt.action_seq = action_seq;
            g_ble.send_ctrl(pkt);
        }

        render_hud(in, st, has_st, l_wink_active, r_wink_active, time_s);

        int64_t spent_ms = (esp_timer_get_time() - now_us) / 1000LL;
        int delay_ms = 20 - (int)spent_ms;
        if (delay_ms < 2) delay_ms = 2;
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}

}  // namespace

extern "C" void stackchan_remote_start(void) {
    eh_cmd_register("remote", "StackChan BLE Remote (status|rotate|bootloader)", cmd_remote);
    xTaskCreatePinnedToCore(remote_task, "sc_remote", 12288, nullptr, 5, nullptr, 1);
}
