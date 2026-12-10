#include "hw_joystick.hpp"

#include <M5GFX.h>
#include <cmath>
#include <cstring>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "led_strip.h"

static const char *TAG = "HW_JOY";

// M5GFX uses I2C_NUM_1 for AtomS3R internal LP5562 backlight (GPIO45/GPIO0),
// so Atom Joystick expansion bus (GPIO38/GPIO39) MUST use I2C_NUM_0!
static constexpr int JOY_I2C_PORT = 0;
static constexpr int JOY_SDA_GPIO = 38;
static constexpr int JOY_SCL_GPIO = 39;
static constexpr uint8_t JOY_I2C_ADDR = 0x59;
static constexpr uint32_t JOY_I2C_FREQ = 400000;

static bool joy_read_reg(uint8_t reg, uint8_t *buf, size_t len) {
    // Separate Write(reg)+STOP then Read(len)+STOP matches STM32F030 Atom Joystick firmware
    if (!lgfx::i2c::transactionWrite(JOY_I2C_PORT, JOY_I2C_ADDR, &reg, 1, JOY_I2C_FREQ).has_value()) {
        return false;
    }
    if (!lgfx::i2c::transactionRead(JOY_I2C_PORT, JOY_I2C_ADDR, buf, len, JOY_I2C_FREQ).has_value()) {
        return false;
    }
    return true;
}

static constexpr uint8_t REG_JOY1_12B = 0x00; // 4 bytes: X(2B LE), Y(2B LE)
static constexpr uint8_t REG_JOY2_12B = 0x20; // 4 bytes: X(2B LE), Y(2B LE)
static constexpr uint8_t REG_BAT_MV   = 0x60; // 4 bytes: bat2(2B LE), bat1(2B LE)
static constexpr uint8_t REG_BUTTONS  = 0x70; // 4 bytes: BTN1, BTN2, BTNA, BTNB (0=pressed)
static constexpr uint8_t REG_FW_VER   = 0xFE;

static constexpr gpio_num_t SCREEN_BTN_GPIO = GPIO_NUM_41;
static constexpr gpio_num_t BUZZER_GPIO     = GPIO_NUM_5;
static constexpr int        LED_GPIO        = 6;
static constexpr int        LED_COUNT       = 2;

static uint32_t now_ms() {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

void AtomJoystickHW::init() {
    // 1. AtomS3R Screen Button (GPIO41, active-low)
    gpio_config_t btn_cfg = {};
    btn_cfg.pin_bit_mask = 1ULL << SCREEN_BTN_GPIO;
    btn_cfg.mode = GPIO_MODE_INPUT;
    btn_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    btn_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    btn_cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&btn_cfg);

    // 2. Atom Joystick I2C on port 1 (GPIO38 SDA / GPIO39 SCL)
    lgfx::i2c::init(JOY_I2C_PORT, JOY_SDA_GPIO, JOY_SCL_GPIO);
    i2c_inited_ = true;
    probe_and_calibrate();

    // 3. Passive Buzzer on GPIO5 via LEDC PWM
    ledc_timer_config_t tcfg = {};
    tcfg.speed_mode = LEDC_LOW_SPEED_MODE;
    tcfg.duty_resolution = LEDC_TIMER_10_BIT;
    tcfg.timer_num = LEDC_TIMER_0;
    tcfg.freq_hz = 2000;
    tcfg.clk_cfg = LEDC_AUTO_CLK;
    if (ledc_timer_config(&tcfg) == ESP_OK) {
        ledc_channel_config_t ccfg = {};
        ccfg.gpio_num = BUZZER_GPIO;
        ccfg.speed_mode = LEDC_LOW_SPEED_MODE;
        ccfg.channel = LEDC_CHANNEL_0;
        ccfg.intr_type = LEDC_INTR_DISABLE;
        ccfg.timer_sel = LEDC_TIMER_0;
        ccfg.duty = 0;
        ccfg.hpoint = 0;
        if (ledc_channel_config(&ccfg) == ESP_OK) {
            buzzer_inited_ = true;
        }
    }

    // 4. 2x WS2812C RGB LEDs on GPIO6 via RMT led_strip
    led_strip_config_t scfg = {};
    scfg.strip_gpio_num = LED_GPIO;
    scfg.max_leds = LED_COUNT;
    scfg.led_model = LED_MODEL_WS2812;
    scfg.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;

    led_strip_rmt_config_t rcfg = {};
    rcfg.clk_src = RMT_CLK_SRC_DEFAULT;
    rcfg.resolution_hz = 10 * 1000 * 1000;
    rcfg.flags.with_dma = false;

    led_strip_handle_t strip = nullptr;
    if (led_strip_new_rmt_device(&scfg, &rcfg, &strip) == ESP_OK) {
        strip_ = strip;
        led_strip_clear(strip);
        ESP_LOGI(TAG, "WS2812C ready on GPIO%d", LED_GPIO);
    }
}

bool AtomJoystickHW::probe_and_calibrate() {
    static bool scanned_once = false;
    if (!scanned_once) {
        scanned_once = true;
        int found = 0;
        for (uint8_t addr = 0x08; addr <= 0x77; ++addr) {
            bool ack = lgfx::i2c::beginTransaction(JOY_I2C_PORT, addr, JOY_I2C_FREQ).has_value() &&
                       lgfx::i2c::endTransaction(JOY_I2C_PORT).has_value();
            if (ack) {
                ESP_LOGI(TAG, "I2C0 scan found device at 0x%02X", addr);
                found++;
            }
        }
        if (found == 0) {
            ESP_LOGW(TAG, "I2C0 scan (SDA=%d,SCL=%d): no devices found (is Atom JoyStick power switch ON?)",
                     JOY_SDA_GPIO, JOY_SCL_GPIO);
        }
    }

    uint8_t ver = 0;
    uint8_t test_b1[4] = {};
    bool ok_ver = joy_read_reg(REG_FW_VER, &ver, 1);
    bool ok_j1  = joy_read_reg(REG_JOY1_12B, test_b1, 4);
    if (!ok_ver && !ok_j1) {
        connected_ = false;
        return false;
    }

    // Sample stick centers while idle
    double s1x = 0, s1y = 0, s2x = 0, s2y = 0;
    int valid = 0;
    for (int i = 0; i < 10; ++i) {
        uint8_t b1[4] = {}, b2[4] = {};
        if (joy_read_reg(REG_JOY1_12B, b1, 4) && joy_read_reg(REG_JOY2_12B, b2, 4)) {
            uint16_t x1 = (uint16_t)(b1[0] | (b1[1] << 8));
            uint16_t y1 = (uint16_t)(b1[2] | (b1[3] << 8));
            uint16_t x2 = (uint16_t)(b2[0] | (b2[1] << 8));
            uint16_t y2 = (uint16_t)(b2[2] | (b2[3] << 8));
            if (x1 <= 4095 && y1 <= 4095 && x2 <= 4095 && y2 <= 4095) {
                s1x += x1; s1y += y1; s2x += x2; s2y += y2;
                valid++;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    if (valid >= 4) {
        float m1x = (float)(s1x / valid);
        float m1y = (float)(s1y / valid);
        float m2x = (float)(s2x / valid);
        float m2y = (float)(s2y / valid);
        c1x_ = (m1x > 1200 && m1x < 2900) ? m1x : 2048.0f;
        c1y_ = (m1y > 1200 && m1y < 2900) ? m1y : 2048.0f;
        c2x_ = (m2x > 1200 && m2x < 2900) ? m2x : 2048.0f;
        c2y_ = (m2y > 1200 && m2y < 2900) ? m2y : 2048.0f;
    }

    connected_ = true;
    ESP_LOGI(TAG, "Atom JoyStick detected (FW v%u) centers=(%.0f,%.0f)/(%.0f,%.0f)",
             ver, c1x_, c1y_, c2x_, c2y_);
    return true;
}

float AtomJoystickHW::norm_axis(uint16_t raw, float center) {
    float v = ((float)raw - center) / 1700.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    if (fabsf(v) < 0.16f) return 0.0f;
    // Re-scale outside deadzone
    float s = (fabsf(v) - 0.16f) / (1.0f - 0.16f);
    return (v < 0.0f) ? -s : s;
}

void AtomJoystickHW::poll(JoyInput &out, bool inverted_180, uint32_t dt_ms) {
    uint32_t t = now_ms();
    if (!connected_ && (t - last_probe_ms_ > 1500)) {
        last_probe_ms_ = t;
        probe_and_calibrate();
    }

    out.connected = connected_;
    out.btn_screen = (gpio_get_level(SCREEN_BTN_GPIO) == 0);

    bool raw_l = false, raw_r = false, raw_ls = false, raw_rs = false;
    float j1x = 0.0f, j1y = 0.0f, j2x = 0.0f, j2y = 0.0f;

    if (connected_) {
        uint8_t b1[4] = {}, b2[4] = {}, btns[4] = {1, 1, 1, 1};
        bool ok1 = joy_read_reg(REG_JOY1_12B, b1, 4);
        bool ok2 = joy_read_reg(REG_JOY2_12B, b2, 4);
        bool ok3 = joy_read_reg(REG_BUTTONS,  btns, 4);
        if (ok1 && ok2 && ok3) {
            out.raw_j1x = (uint16_t)(b1[0] | (b1[1] << 8));
            out.raw_j1y = (uint16_t)(b1[2] | (b1[3] << 8));
            out.raw_j2x = (uint16_t)(b2[0] | (b2[1] << 8));
            out.raw_j2y = (uint16_t)(b2[2] | (b2[3] << 8));

            j1x = norm_axis(out.raw_j1x, c1x_);
            j1y = norm_axis(out.raw_j1y, c1y_);
            j2x = norm_axis(out.raw_j2x, c2x_);
            j2y = norm_axis(out.raw_j2y, c2y_);

            raw_l  = (btns[0] == 0);
            raw_r  = (btns[1] == 0);
            raw_ls = (btns[2] == 0);
            raw_rs = (btns[3] == 0);

            if (t - last_bat_ms_ > 2000) {
                last_bat_ms_ = t;
                uint8_t bat[4] = {};
                if (joy_read_reg(REG_BAT_MV, bat, 4)) {
                    bat2_mv_ = (uint16_t)(bat[0] | (bat[1] << 8));
                    bat1_mv_ = (uint16_t)(bat[2] | (bat[3] << 8));
                }
            }
        } else {
            connected_ = false;
            last_probe_ms_ = t;
        }
    }

    if (inverted_180) {
        out.left_x = -j2x;
        out.left_y = -j2y;
        out.right_x = -j1x;
        out.right_y = -j1y;
        out.btn_left = raw_r;
        out.btn_right = raw_l;
        out.btn_left_stick = raw_rs;
        out.btn_right_stick = raw_ls;
    } else {
        out.left_x = j1x;
        out.left_y = j1y;
        out.right_x = j2x;
        out.right_y = j2y;
        out.btn_left = raw_l;
        out.btn_right = raw_r;
        out.btn_left_stick = raw_ls;
        out.btn_right_stick = raw_rs;
    }

    out.btn_left_pressed   = out.btn_left   && !prev_left_;
    out.btn_right_pressed  = out.btn_right  && !prev_right_;
    out.btn_screen_pressed = out.btn_screen && !prev_screen_;
    prev_left_ = out.btn_left;
    prev_right_ = out.btn_right;
    prev_screen_ = out.btn_screen;

    out.bat1_mv = bat1_mv_;
    out.bat2_mv = bat2_mv_;

    update_buzzer(dt_ms);
    update_leds(inverted_180, dt_ms);
}

void AtomJoystickHW::set_muted(bool muted) {
    muted_ = muted;
    if (muted_) {
        clear_notes();
        set_buzzer_freq(0);
    }
}

void AtomJoystickHW::clear_notes() {
    note_head_ = note_tail_ = 0;
    note_rem_ms_ = 0;
}

void AtomJoystickHW::queue_note(uint16_t freq, uint16_t ms) {
    int next = (note_tail_ + 1) % MAX_NOTES;
    if (next == note_head_) return;
    notes_[note_tail_] = {freq, ms};
    note_tail_ = next;
}

void AtomJoystickHW::set_buzzer_freq(uint16_t freq) {
    if (!buzzer_inited_) return;
    if (freq == 0 || muted_) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    } else {
        ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, freq);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 320); // ~31% crisp tone
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
}

void AtomJoystickHW::update_buzzer(uint32_t dt_ms) {
    if (!buzzer_inited_ || muted_) return;
    if (note_rem_ms_ > 0) {
        note_rem_ms_ -= (int)dt_ms;
        if (note_rem_ms_ > 0) return;
    }
    if (note_head_ != note_tail_) {
        ToneNote n = notes_[note_head_];
        note_head_ = (note_head_ + 1) % MAX_NOTES;
        note_rem_ms_ = n.ms;
        set_buzzer_freq(n.freq);
    } else {
        set_buzzer_freq(0);
    }
}

void AtomJoystickHW::play_sfx(SoundEffect sfx, int param) {
    if (muted_ || !buzzer_inited_) return;
    switch (sfx) {
        case SFX_FLIPPER:
            if (note_head_ == note_tail_ && note_rem_ms_ <= 0) {
                queue_note(210, 14);
                queue_note(360, 10);
            }
            break;
        case SFX_BUMPER: {
            clear_notes();
            int base = 520 + (param % 8) * 65;
            queue_note((uint16_t)base, 22);
            queue_note((uint16_t)(base + 240), 30);
            break;
        }
        case SFX_SLING:
            clear_notes();
            queue_note(420, 16);
            queue_note(700, 20);
            break;
        case SFX_TARGET:
            clear_notes();
            queue_note(660, 22);
            queue_note(990, 32);
            break;
        case SFX_LANE:
            clear_notes();
            queue_note(784, 20);
            queue_note(1046, 28);
            break;
        case SFX_PLUNGER_TICK:
            if (note_head_ == note_tail_ && note_rem_ms_ <= 0) {
                queue_note((uint16_t)(260 + param * 40), 10);
            }
            break;
        case SFX_LAUNCH:
            clear_notes();
            queue_note(240, 22);
            queue_note(360, 22);
            queue_note(540, 24);
            queue_note(820, 36);
            break;
        case SFX_KICKBACK:
            clear_notes();
            queue_note(330, 20);
            queue_note(660, 25);
            queue_note(1100, 35);
            break;
        case SFX_BALL_SAVE:
            clear_notes();
            queue_note(523, 30);
            queue_note(659, 30);
            queue_note(784, 50);
            break;
        case SFX_MULTIBALL:
            clear_notes();
            queue_note(523, 55);
            queue_note(659, 55);
            queue_note(784, 55);
            queue_note(1046, 80);
            queue_note(784, 55);
            queue_note(1046, 120);
            break;
        case SFX_NUDGE:
            clear_notes();
            queue_note(140, 28);
            break;
        case SFX_TILT:
            clear_notes();
            queue_note(110, 140);
            queue_note(0, 40);
            queue_note(95, 160);
            break;
        case SFX_DRAIN:
            clear_notes();
            queue_note(392, 65);
            queue_note(311, 65);
            queue_note(233, 120);
            break;
        case SFX_GAME_OVER:
            clear_notes();
            queue_note(392, 80);
            queue_note(349, 80);
            queue_note(311, 80);
            queue_note(261, 200);
            break;
        case SFX_HIGH_SCORE:
            clear_notes();
            queue_note(523, 60);
            queue_note(659, 60);
            queue_note(784, 60);
            queue_note(1046, 70);
            queue_note(1318, 160);
            break;
        case SFX_START:
            clear_notes();
            queue_note(440, 40);
            queue_note(554, 40);
            queue_note(659, 60);
            break;
        default:
            break;
    }
}

void AtomJoystickHW::flash_led(int side, uint8_t r, uint8_t g, uint8_t b, float duration_s) {
    if (side < 0 || side > 1) {
        flash_led(0, r, g, b, duration_s);
        flash_led(1, r, g, b, duration_s);
        return;
    }
    leds_[side].r = r;
    leds_[side].g = g;
    leds_[side].b = b;
    leds_[side].timer = duration_s;
    leds_[side].duration = duration_s > 0.01f ? duration_s : 0.01f;
}

void AtomJoystickHW::set_rainbow(bool enable) {
    rainbow_ = enable;
}

static void hsv_rgb(float h, float v, uint8_t &r, uint8_t &g, uint8_t &b) {
    h = fmodf(h, 360.0f);
    if (h < 0) h += 360.0f;
    float c = v;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float rp = 0, gp = 0, bp = 0;
    if (h < 60)       { rp = c; gp = x; }
    else if (h < 120) { rp = x; gp = c; }
    else if (h < 180) { gp = c; bp = x; }
    else if (h < 240) { gp = x; bp = c; }
    else if (h < 300) { rp = x; bp = c; }
    else              { rp = c; bp = x; }
    r = (uint8_t)(rp * 255.0f);
    g = (uint8_t)(gp * 255.0f);
    b = (uint8_t)(bp * 255.0f);
}

void AtomJoystickHW::update_leds(bool inverted_180, uint32_t dt_ms) {
    if (!strip_) return;
    auto strip = static_cast<led_strip_handle_t>(strip_);
    float dt = dt_ms / 1000.0f;

    if (rainbow_) {
        rainbow_phase_ += dt * 240.0f;
        uint8_t r0, g0, b0, r1, g1, b1;
        hsv_rgb(rainbow_phase_, 0.16f, r0, g0, b0);
        hsv_rgb(rainbow_phase_ + 180.0f, 0.16f, r1, g1, b1);
        led_strip_set_pixel(strip, 0, r0, g0, b0);
        led_strip_set_pixel(strip, 1, r1, g1, b1);
        led_strip_refresh(strip);
        return;
    }

    for (int side = 0; side < 2; ++side) {
        int phys = inverted_180 ? (1 - side) : side;
        if (leds_[side].timer > 0.0f) {
            leds_[side].timer -= dt;
            if (leds_[side].timer < 0.0f) leds_[side].timer = 0.0f;
            float k = (leds_[side].timer / leds_[side].duration) * 0.28f; // cap brightness nicely
            led_strip_set_pixel(strip, phys,
                (uint8_t)(leds_[side].r * k),
                (uint8_t)(leds_[side].g * k),
                (uint8_t)(leds_[side].b * k));
        } else {
            // Subtle ambient neon standby glow
            if (side == 0) led_strip_set_pixel(strip, phys, 0, 5, 9);
            else           led_strip_set_pixel(strip, phys, 9, 3, 0);
        }
    }
    led_strip_refresh(strip);
}
