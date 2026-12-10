#include "pinball_game.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include "esp_random.h"
#include "nvs.h"

// RGB565 neon arcade palette
static constexpr uint16_t C_BG          = 0x0823; // deep midnight indigo
static constexpr uint16_t C_HUD_BG      = 0x1045;
static constexpr uint16_t C_WALL        = 0x4A77; // electric steel blue
static constexpr uint16_t C_WALL_BRIGHT = 0x7DFD;
static constexpr uint16_t C_CYAN        = 0x07FF;
static constexpr uint16_t C_MAGENTA     = 0xF81F;
static constexpr uint16_t C_YELLOW      = 0xFFE0;
static constexpr uint16_t C_ORANGE      = 0xFD20;
static constexpr uint16_t C_GREEN       = 0x07E8;
static constexpr uint16_t C_RED         = 0xF945;
static constexpr uint16_t C_WHITE       = 0xFFFF;
static constexpr uint16_t C_DIM         = 0x632C;
static constexpr uint16_t C_FLIPPER_L   = 0x07FF;
static constexpr uint16_t C_FLIPPER_R   = 0xFD60;

static constexpr float PI_F = 3.14159265f;
static constexpr float GRAVITY = 215.0f; // px/s^2 tuned for 128px playfield
static constexpr float MAX_SPEED = 290.0f;

// Table geometry constants
static constexpr float FIELD_L = 4.0f;
static constexpr float FIELD_R = 113.0f;     // divider wall between field & shooter lane
static constexpr float SHOOT_R = 124.0f;     // outer right wall of shooter lane
static constexpr float FIELD_TOP = 13.0f;

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static float frand01() {
    return (float)(esp_random() & 0xFFFF) / 65535.0f;
}

void PinballGame::init(AtomJoystickHW *hw) {
    hw_ = hw;
    load_nvs();

    // Initialize flippers (pivot at bottom of funnel)
    // Left flipper: pivot (34, 113), extends right-down at rest (+28 deg), snaps up (-30 deg)
    flippers_[0] = {
        .px = 34.0f, .py = 113.0f,
        .len = 22.0f,
        .r_base = 3.0f, .r_tip = 2.0f,
        .rest_angle = 28.0f * PI_F / 180.0f,
        .active_angle = -32.0f * PI_F / 180.0f,
        .angle = 28.0f * PI_F / 180.0f,
        .prev_angle = 28.0f * PI_F / 180.0f,
        .omega = 0.0f,
        .is_left = true,
        .pressed = false,
    };

    // Right flipper: pivot (83, 113), extends left-down at rest (180-28=152 deg), snaps up (180+32=212 deg)
    flippers_[1] = {
        .px = 83.0f, .py = 113.0f,
        .len = 22.0f,
        .r_base = 3.0f, .r_tip = 2.0f,
        .rest_angle = 152.0f * PI_F / 180.0f,
        .active_angle = 212.0f * PI_F / 180.0f,
        .angle = 152.0f * PI_F / 180.0f,
        .prev_angle = 152.0f * PI_F / 180.0f,
        .omega = 0.0f,
        .is_left = false,
        .pressed = false,
    };

    reset_table_elements();
    phase_ = GamePhase::TITLE;
}

void PinballGame::load_nvs() {
    nvs_handle_t h;
    if (nvs_open("pinball", NVS_READONLY, &h) == ESP_OK) {
        uint32_t hs = 0;
        if (nvs_get_u32(h, "hi", &hs) == ESP_OK) high_score_ = hs;
        uint8_t rot = 0;
        if (nvs_get_u8(h, "rot180", &rot) == ESP_OK) inverted_180_ = (rot != 0);
        nvs_close(h);
    }
}

void PinballGame::save_high_score() {
    nvs_handle_t h;
    if (nvs_open("pinball", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, "hi", high_score_);
        nvs_commit(h);
        nvs_close(h);
    }
}

void PinballGame::save_rotation() {
    nvs_handle_t h;
    if (nvs_open("pinball", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "rot180", inverted_180_ ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

void PinballGame::reset_high_score() {
    high_score_ = 0;
    save_high_score();
}

void PinballGame::toggle_rotation() {
    inverted_180_ = !inverted_180_;
    save_rotation();
    if (hw_) hw_->play_sfx(SFX_LANE);
    show_banner(inverted_180_ ? "FLIP 180" : "NORMAL", C_CYAN, 1.0f);
}

void PinballGame::reset_table_elements() {
    // 3 classic triangular pop bumpers
    bumpers_[0] = { 46.0f, 44.0f, 8.0f, C_CYAN,    100, 0.0f };
    bumpers_[1] = { 76.0f, 44.0f, 8.0f, C_MAGENTA, 100, 0.0f };
    bumpers_[2] = { 61.0f, 62.0f, 8.5f, C_YELLOW,  150, 0.0f };

    // 3 drop targets along left wall
    targets_[0] = { FIELD_L + 1.5f, 46.0f, 55.0f, false, 0.0f };
    targets_[1] = { FIELD_L + 1.5f, 58.0f, 67.0f, false, 0.0f };
    targets_[2] = { FIELD_L + 1.5f, 70.0f, 79.0f, false, 0.0f };

    // 3 top rollover lanes (A - B - C)
    lanes_[0] = { 43.0f, 23.0f, 'A', false, 0.0f };
    lanes_[1] = { 59.0f, 22.0f, 'B', false, 0.0f };
    lanes_[2] = { 75.0f, 23.0f, 'C', false, 0.0f };
}

void PinballGame::start_new_game() {
    score_ = 0;
    new_record_ = false;
    balls_left_ = 3;
    multiplier_ = 1;
    combo_ = 0;
    combo_timer_ = 0.0f;
    kickback_armed_ = true;
    tilt_heat_ = 0.0f;
    tilt_lock_timer_ = 0.0f;
    plunger_pull_ = 0.0f;
    plunger_peak_ = 0.0f;
    plunger_holding_btn_ = false;

    for (auto &b : balls_) b.active = false;
    for (auto &s : sparks_) s.active = false;
    for (auto &p : popups_) p.active = false;

    reset_table_elements();
    spawn_shooter_ball();
    phase_ = GamePhase::PLAYING;
    if (hw_) {
        hw_->set_rainbow(false);
        hw_->play_sfx(SFX_START);
        hw_->flash_led(-1, 0, 255, 200, 0.25f);
    }
    show_banner("BALL 1", C_CYAN, 1.1f);
}

void PinballGame::spawn_shooter_ball() {
    for (auto &b : balls_) {
        if (!b.active) {
            b.active = true;
            b.in_shooter = true;
            b.x = 118.5f;
            b.y = 114.0f;
            b.vx = 0.0f;
            b.vy = 0.0f;
            b.trail_valid = false;
            plunger_pull_ = 0.0f;
            plunger_peak_ = 0.0f;
            return;
        }
    }
}

void PinballGame::spawn_multiball() {
    int active = 0;
    for (const auto &b : balls_) if (b.active) active++;
    if (active >= 2) return;

    for (auto &b : balls_) {
        if (!b.active) {
            b.active = true;
            b.in_shooter = false;
            b.x = 60.0f;
            b.y = 28.0f;
            b.vx = (frand01() > 0.5f ? 1.0f : -1.0f) * (55.0f + frand01() * 35.0f);
            b.vy = 20.0f;
            b.trail_valid = false;
            emit_sparks(b.x, b.y, C_YELLOW, 12);
            if (hw_) {
                hw_->play_sfx(SFX_MULTIBALL);
                hw_->set_rainbow(true);
            }
            show_banner("MULTIBALL!", C_YELLOW, 1.8f);
            return;
        }
    }
}

void PinballGame::show_banner(const char *txt, uint16_t color, float dur) {
    snprintf(banner_text_, sizeof(banner_text_), "%s", txt);
    banner_color_ = color;
    banner_timer_ = dur;
}

void PinballGame::add_score(int base_pts, float x, float y, uint16_t color, const char *custom_label) {
    uint32_t pts = (uint32_t)(base_pts * multiplier_);
    score_ += pts;
    if (score_ > high_score_) {
        high_score_ = score_;
        if (!new_record_) {
            new_record_ = true;
        }
    }

    // Spawn floating popup
    for (auto &p : popups_) {
        if (!p.active) {
            p.active = true;
            p.x = clampf(x, 12.0f, 102.0f);
            p.y = clampf(y, 20.0f, 110.0f);
            p.life = 0.75f;
            p.color = color;
            if (custom_label) {
                snprintf(p.text, sizeof(p.text), "%s", custom_label);
            } else {
                snprintf(p.text, sizeof(p.text), "+%lu", (unsigned long)pts);
            }
            break;
        }
    }
}

void PinballGame::emit_sparks(float x, float y, uint16_t color, int count) {
    int emitted = 0;
    for (auto &s : sparks_) {
        if (!s.active && emitted < count) {
            float a = frand01() * 2.0f * PI_F;
            float spd = 30.0f + frand01() * 80.0f;
            s.active = true;
            s.x = x;
            s.y = y;
            s.vx = cosf(a) * spd;
            s.vy = sinf(a) * spd;
            s.max_life = 0.22f + frand01() * 0.22f;
            s.life = s.max_life;
            s.color = color;
            emitted++;
        }
    }
}

void PinballGame::apply_nudge(float nx, float ny) {
    if (nudge_cooldown_ > 0.0f || tilt_lock_timer_ > 0.0f) return;
    nudge_cooldown_ = 0.28f;
    tilt_heat_ += 1.0f;

    shake_x_ = nx * 2.5f;
    shake_y_ = ny * 2.5f;
    shake_timer_ = 0.14f;

    if (tilt_heat_ >= 3.2f) {
        tilt_lock_timer_ = 1.6f;
        tilt_heat_ = 0.0f;
        show_banner("TILT!", C_RED, 1.5f);
        if (hw_) {
            hw_->play_sfx(SFX_TILT);
            hw_->flash_led(-1, 255, 0, 0, 0.5f);
        }
        return;
    }

    for (auto &b : balls_) {
        if (b.active && !b.in_shooter) {
            b.vx += nx * 42.0f;
            b.vy += ny * 38.0f - 12.0f;
        }
    }
    if (hw_) {
        hw_->play_sfx(SFX_NUDGE);
        hw_->flash_led(-1, 255, 120, 0, 0.12f);
    }
}

void PinballGame::update(const JoyInput &in, float dt) {
    if (dt > 0.04f) dt = 0.04f;
    anim_time_ += dt;
    joy_connected_ = in.connected;

    // Hold BOTH stick clicks (L-stick + R-stick) for 0.6s to flip 180 deg
    if (in.btn_left_stick && in.btn_right_stick) {
        rot_hold_timer_ += dt;
        if (rot_hold_timer_ >= 0.6f) {
            rot_hold_timer_ = -1.0f; // prevent re-trigger until released
            toggle_rotation();
        }
    } else {
        rot_hold_timer_ = 0.0f;
    }

    if (banner_timer_ > 0.0f) banner_timer_ -= dt;

    // Title screen
    if (phase_ == GamePhase::TITLE) {
        demo_x_ += demo_vx_ * dt;
        demo_y_ += demo_vy_ * dt;
        if (demo_x_ < 10.0f || demo_x_ > 118.0f) { demo_vx_ = -demo_vx_; demo_x_ = clampf(demo_x_, 10.0f, 118.0f); }
        if (demo_y_ < 18.0f || demo_y_ > 118.0f) { demo_vy_ = -demo_vy_; demo_y_ = clampf(demo_y_, 18.0f, 118.0f); }

        if (in.btn_left_pressed || in.btn_right_pressed || in.btn_screen_pressed) {
            start_new_game();
        }
        return;
    }

    // Game over screen
    if (phase_ == GamePhase::GAME_OVER) {
        if (in.btn_left_pressed || in.btn_right_pressed || in.btn_screen_pressed) {
            start_new_game();
        }
        return;
    }

    // PLAYING PHASE
    // Screen button short press toggles sound mute
    if (in.btn_screen_pressed && hw_) {
        hw_->set_muted(!hw_->is_muted());
        show_banner(hw_->is_muted() ? "SOUND OFF" : "SOUND ON", C_WHITE, 0.8f);
    }

    // Timers
    if (combo_timer_ > 0.0f) {
        combo_timer_ -= dt;
        if (combo_timer_ <= 0.0f) combo_ = 0;
    }
    if (ball_save_timer_ > 0.0f) ball_save_timer_ -= dt;
    if (nudge_cooldown_ > 0.0f) nudge_cooldown_ -= dt;
    if (tilt_heat_ > 0.0f) tilt_heat_ = fmaxf(0.0f, tilt_heat_ - dt * 0.45f);
    if (tilt_lock_timer_ > 0.0f) tilt_lock_timer_ -= dt;
    if (shake_timer_ > 0.0f) {
        shake_timer_ -= dt;
        if (shake_timer_ <= 0.0f) { shake_x_ = shake_y_ = 0.0f; }
    }

    for (auto &bmp : bumpers_) if (bmp.flash > 0.0f) bmp.flash = fmaxf(0.0f, bmp.flash - dt);
    for (auto &tgt : targets_) if (tgt.flash > 0.0f) tgt.flash = fmaxf(0.0f, tgt.flash - dt);
    for (auto &ln  : lanes_)   if (ln.cooldown > 0.0f) ln.cooldown = fmaxf(0.0f, ln.cooldown - dt);

    // Check if any ball is waiting in the shooter lane
    Ball *shooter_ball = nullptr;
    for (auto &b : balls_) {
        if (b.active && b.in_shooter && b.y > 100.0f) {
            shooter_ball = &b;
            break;
        }
    }

    // Dual-hand Flipper Controls!
    // Left Hand: Left Face Button OR Left Stick Click OR pushing Left Stick Y strongly
    bool want_left = in.btn_left || in.btn_left_stick || (fabsf(in.left_y) > 0.55f);
    // Right Hand: Right Face Button OR Right Stick Click OR pushing Right Stick Y (when not launching)
    bool want_right = in.btn_right || in.btn_right_stick || (!shooter_ball && fabsf(in.right_y) > 0.55f);

    if (tilt_lock_timer_ > 0.0f) {
        want_left = false;
        want_right = false;
    }

    // Flipper rising edge -> sound + LED + A-B-C rollover lane cycling!
    bool left_just_up = want_left && !flippers_[0].pressed;
    bool right_just_up = want_right && !flippers_[1].pressed;

    if (left_just_up) {
        if (hw_) {
            hw_->play_sfx(SFX_FLIPPER);
            hw_->flash_led(0, 0, 220, 255, 0.10f);
        }
        // Classic pinball lane rotate left
        bool tmp = lanes_[0].lit;
        lanes_[0].lit = lanes_[1].lit;
        lanes_[1].lit = lanes_[2].lit;
        lanes_[2].lit = tmp;
    }
    if (right_just_up && !shooter_ball) {
        if (hw_) {
            hw_->play_sfx(SFX_FLIPPER);
            hw_->flash_led(1, 255, 160, 0, 0.10f);
        }
        // Classic pinball lane rotate right
        bool tmp = lanes_[2].lit;
        lanes_[2].lit = lanes_[1].lit;
        lanes_[1].lit = lanes_[0].lit;
        lanes_[0].lit = tmp;
    }

    flippers_[0].pressed = want_left;
    flippers_[1].pressed = shooter_ball ? false : want_right;

    // Right Hand Analog Plunger (Right Stick Y pull OR hold Right Button while ball in shooter)
    if (shooter_ball) {
        float stick_pull = fabsf(in.right_y);
        if (stick_pull > 0.05f) {
            plunger_pull_ = clampf(stick_pull, 0.0f, 1.0f);
            if (plunger_pull_ > plunger_peak_) plunger_peak_ = plunger_pull_;
            int tick = (int)(plunger_pull_ * 6.0f);
            if (tick != last_plunger_tick_ && hw_) {
                last_plunger_tick_ = tick;
                hw_->play_sfx(SFX_PLUNGER_TICK, tick);
            }
        } else if (in.btn_right || in.btn_right_stick) {
            plunger_holding_btn_ = true;
            plunger_pull_ = clampf(plunger_pull_ + dt * 1.15f, 0.0f, 1.0f);
            plunger_peak_ = plunger_pull_;
            int tick = (int)(plunger_pull_ * 6.0f);
            if (tick != last_plunger_tick_ && hw_) {
                last_plunger_tick_ = tick;
                hw_->play_sfx(SFX_PLUNGER_TICK, tick);
            }
        } else if (plunger_peak_ > 0.12f || plunger_holding_btn_) {
            // RELEASE -> LAUNCH!
            float power = clampf(plunger_peak_, 0.35f, 1.0f);
            shooter_ball->vy = -(185.0f + power * 105.0f + frand01() * 14.0f);
            shooter_ball->vx = 0.0f;
            plunger_pull_ = 0.0f;
            plunger_peak_ = 0.0f;
            plunger_holding_btn_ = false;
            last_plunger_tick_ = 0;
            ball_save_timer_ = 4.5f;
            if (hw_) {
                hw_->play_sfx(SFX_LAUNCH);
                hw_->flash_led(1, 0, 255, 120, 0.22f);
            }
        } else {
            plunger_pull_ = 0.0f;
            last_plunger_tick_ = 0;
        }
    } else {
        plunger_pull_ = 0.0f;
        plunger_peak_ = 0.0f;
        plunger_holding_btn_ = false;
    }

    // Left Hand Table Nudge (quick X flick on Left Stick while in play)
    if (!shooter_ball && fabsf(in.left_x) > 0.72f) {
        apply_nudge(in.left_x > 0 ? 1.0f : -1.0f, -0.3f);
    }

    // Run 4 physics sub-steps per frame (240 Hz!) for zero tunneling
    constexpr int SUBSTEPS = 4;
    float sub_dt = dt / (float)SUBSTEPS;
    for (int s = 0; s < SUBSTEPS; ++s) {
        step_physics(sub_dt);
    }

    // Update trails
    for (auto &b : balls_) {
        if (b.active) {
            if (!b.trail_valid) {
                for (int i = 0; i < 4; ++i) { b.trail_x[i] = b.x; b.trail_y[i] = b.y; }
                b.trail_valid = true;
            } else {
                for (int i = 3; i > 0; --i) {
                    b.trail_x[i] = b.trail_x[i - 1];
                    b.trail_y[i] = b.trail_y[i - 1];
                }
                b.trail_x[0] = b.x;
                b.trail_y[0] = b.y;
            }
        }
    }

    // Update particles
    for (auto &s : sparks_) {
        if (s.active) {
            s.life -= dt;
            if (s.life <= 0.0f) { s.active = false; continue; }
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            s.vy += 120.0f * dt;
        }
    }

    // Update popups
    for (auto &p : popups_) {
        if (p.active) {
            p.life -= dt;
            p.y -= 14.0f * dt;
            if (p.life <= 0.0f) p.active = false;
        }
    }

    // Check active ball count & turn off multiball rainbow when down to 1 ball
    int active_cnt = 0;
    for (const auto &b : balls_) if (b.active) active_cnt++;
    if (active_cnt <= 1 && hw_) {
        hw_->set_rainbow(false);
    }
}

void PinballGame::collide_segment(Ball &b, float x1, float y1, float x2, float y2,
                                  float restitution, float extra_kick, bool *hit_out) {
    float dx = x2 - x1;
    float dy = y2 - y1;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-6f) return;

    float t = ((b.x - x1) * dx + (b.y - y1) * dy) / len2;
    t = clampf(t, 0.0f, 1.0f);
    float cx = x1 + t * dx;
    float cy = y1 + t * dy;

    float rx = b.x - cx;
    float ry = b.y - cy;
    float dist2 = rx * rx + ry * ry;
    if (dist2 < BALL_R * BALL_R && dist2 > 1e-8f) {
        float dist = sqrtf(dist2);
        float nx = rx / dist;
        float ny = ry / dist;

        // Push out
        b.x = cx + nx * (BALL_R + 0.05f);
        b.y = cy + ny * (BALL_R + 0.05f);

        float vn = b.vx * nx + b.vy * ny;
        if (vn < 0.0f) {
            b.vx -= (1.0f + restitution) * vn * nx;
            b.vy -= (1.0f + restitution) * vn * ny;
            if (extra_kick > 0.0f) {
                b.vx += nx * extra_kick;
                b.vy += ny * extra_kick;
            }
            if (hit_out) *hit_out = true;
        }
    }
}

void PinballGame::collide_flipper(Ball &b, const Flipper &f) {
    float tx = f.px + cosf(f.angle) * f.len;
    float ty = f.py + sinf(f.angle) * f.len;

    float dx = tx - f.px;
    float dy = ty - f.py;
    float len2 = dx * dx + dy * dy;
    float t = clampf(((b.x - f.px) * dx + (b.y - f.py) * dy) / len2, 0.0f, 1.0f);
    float cx = f.px + t * dx;
    float cy = f.py + t * dy;

    float flip_r = f.r_base + t * (f.r_tip - f.r_base);
    float min_d = BALL_R + flip_r;

    float rx = b.x - cx;
    float ry = b.y - cy;
    float dist2 = rx * rx + ry * ry;
    if (dist2 < min_d * min_d && dist2 > 1e-8f) {
        float dist = sqrtf(dist2);
        float nx = rx / dist;
        float ny = ry / dist;

        // Push ball outside flipper capsule
        b.x = cx + nx * (min_d + 0.08f);
        b.y = cy + ny * (min_d + 0.08f);

        // Velocity of contact point on rotating flipper: v = omega x r
        float arm_x = cx - f.px;
        float arm_y = cy - f.py;
        float fvx = -f.omega * arm_y;
        float fvy =  f.omega * arm_x;

        float rvx = b.vx - fvx;
        float rvy = b.vy - fvy;
        float rvn = rvx * nx + rvy * ny;

        if (rvn < 0.0f) {
            float rest = (fabsf(f.omega) > 2.0f) ? 0.58f : 0.35f;
            b.vx -= (1.0f + rest) * rvn * nx;
            b.vy -= (1.0f + rest) * rvn * ny;

            // Extra upward arcade snap when flipper is swinging upward!
            bool swinging_up = f.is_left ? (f.omega < -1.5f) : (f.omega > 1.5f);
            if (swinging_up) {
                float leverage = 0.55f + 0.65f * t;
                b.vx += nx * 72.0f * leverage;
                b.vy += ny * 72.0f * leverage;
                emit_sparks(cx, cy, f.is_left ? C_FLIPPER_L : C_FLIPPER_R, 4);
            }
        }
    }
}

void PinballGame::step_physics(float dt) {
    // Update flipper angles smoothly with crisp arcade speed
    for (auto &f : flippers_) {
        f.prev_angle = f.angle;
        float target = f.pressed ? f.active_angle : f.rest_angle;
        float speed = f.pressed ? 24.0f : 15.0f; // rad/s!
        float diff = target - f.angle;
        float max_step = speed * dt;
        if (fabsf(diff) <= max_step) {
            f.angle = target;
        } else {
            f.angle += (diff > 0.0f ? max_step : -max_step);
        }
        f.omega = (f.angle - f.prev_angle) / dt;
    }

    for (auto &b : balls_) {
        if (!b.active) continue;

        // Ball resting on plunger in shooter lane
        if (b.in_shooter) {
            float plunger_top_y = 114.0f + plunger_pull_ * 8.0f;
            b.vy += GRAVITY * dt;
            b.x += b.vx * dt;
            b.y += b.vy * dt;

            // Clamp inside shooter lane
            if (b.x < FIELD_R + BALL_R) {
                if (b.y > 29.0f) {
                    b.x = FIELD_R + BALL_R;
                    if (b.vx < 0) b.vx = -b.vx * 0.4f;
                } else {
                    // Exited top of shooter lane into playfield!
                    b.in_shooter = false;
                }
            }
            if (b.x > SHOOT_R - BALL_R) {
                b.x = SHOOT_R - BALL_R;
                if (b.vx > 0) b.vx = -b.vx * 0.4f;
            }
            // Top-right quarter arch guides ball smoothly into top playfield!
            // Arch center = (98, 39), radius = 26 -> top right at (124, 39) to (98, 13)
            if (b.x > 98.0f && b.y < 39.0f) {
                float dx = b.x - 98.0f;
                float dy = b.y - 39.0f;
                float d = sqrtf(dx * dx + dy * dy);
                float max_r = 26.0f - BALL_R;
                if (d > max_r && d > 1e-4f) {
                    float nx = -dx / d;
                    float ny = -dy / d;
                    b.x = 98.0f - nx * max_r;
                    b.y = 39.0f - ny * max_r;
                    float vn = b.vx * nx + b.vy * ny;
                    if (vn < 0.0f) {
                        b.vx -= 1.55f * vn * nx;
                        b.vy -= 1.55f * vn * ny;
                    }
                }
            }
            if (b.y < FIELD_TOP + BALL_R) {
                b.y = FIELD_TOP + BALL_R;
                if (b.vy < 0) b.vy = -b.vy * 0.6f;
            }
            // Plunger floor
            if (b.y > plunger_top_y) {
                b.y = plunger_top_y;
                if (b.vy > 0) b.vy = 0;
                b.vx *= 0.8f;
            }
            continue;
        }

        // Standard playfield physics
        b.vy += GRAVITY * dt;
        b.vx *= (1.0f - 0.04f * dt);
        b.vy *= (1.0f - 0.04f * dt);

        // Speed cap
        float spd = sqrtf(b.vx * b.vx + b.vy * b.vy);
        if (spd > MAX_SPEED) {
            float k = MAX_SPEED / spd;
            b.vx *= k;
            b.vy *= k;
        }

        b.x += b.vx * dt;
        b.y += b.vy * dt;

        // Outer playfield walls
        if (b.x < FIELD_L + BALL_R) {
            b.x = FIELD_L + BALL_R;
            b.vx = fabsf(b.vx) * 0.78f;
        }
        // Right divider wall (one-way gate blocks re-entry into shooter lane)
        if (b.x > FIELD_R - BALL_R) {
            b.x = FIELD_R - BALL_R;
            b.vx = -fabsf(b.vx) * 0.78f;
        }
        if (b.y < FIELD_TOP + BALL_R) {
            b.y = FIELD_TOP + BALL_R;
            b.vy = fabsf(b.vy) * 0.78f;
        }

        // Top-left curved arch (center (24, 33), radius 20)
        if (b.x < 24.0f && b.y < 33.0f) {
            float dx = b.x - 24.0f;
            float dy = b.y - 33.0f;
            float d = sqrtf(dx * dx + dy * dy);
            float max_r = 20.0f - BALL_R;
            if (d > max_r && d > 1e-4f) {
                float nx = -dx / d;
                float ny = -dy / d;
                b.x = 24.0f - nx * max_r;
                b.y = 33.0f - ny * max_r;
                float vn = b.vx * nx + b.vy * ny;
                if (vn < 0.0f) {
                    b.vx -= 1.65f * vn * nx;
                    b.vy -= 1.65f * vn * ny;
                }
            }
        }
        // Top-right playfield corner curve (center (93, 33), radius 20)
        if (b.x > 93.0f && b.y < 33.0f) {
            float dx = b.x - 93.0f;
            float dy = b.y - 33.0f;
            float d = sqrtf(dx * dx + dy * dy);
            float max_r = 20.0f - BALL_R;
            if (d > max_r && d > 1e-4f) {
                float nx = -dx / d;
                float ny = -dy / d;
                b.x = 93.0f - nx * max_r;
                b.y = 33.0f - ny * max_r;
                float vn = b.vx * nx + b.vy * ny;
                if (vn < 0.0f) {
                    b.vx -= 1.65f * vn * nx;
                    b.vy -= 1.65f * vn * ny;
                }
            }
        }

        // Top A-B-C lane guide dividers
        collide_segment(b, 51.0f, 16.0f, 51.0f, 28.0f, 0.7f, 0.0f);
        collide_segment(b, 67.0f, 16.0f, 67.0f, 28.0f, 0.7f, 0.0f);
        collide_segment(b, 35.0f, 17.0f, 35.0f, 28.0f, 0.7f, 0.0f);
        collide_segment(b, 83.0f, 17.0f, 83.0f, 28.0f, 0.7f, 0.0f);

        // Lower funnel guide rails leading cleanly to left & right flippers
        // Left inlane/funnel: (4, 96) -> (34, 113)
        collide_segment(b, FIELD_L, 96.0f, 34.0f, 113.0f, 0.55f, 0.0f);
        // Right inlane/funnel: (113, 96) -> (83, 113)
        collide_segment(b, FIELD_R, 96.0f, 83.0f, 113.0f, 0.55f, 0.0f);

        // Left & Right triangular slingshots above flippers!
        bool hit_sling_l = false, hit_sling_r = false;
        // Left slingshot triangle: (13, 76), (13, 91), (26, 97)
        collide_segment(b, 13.0f, 76.0f, 26.0f, 97.0f, 0.85f, 72.0f, &hit_sling_l);
        collide_segment(b, 13.0f, 76.0f, 13.0f, 91.0f, 0.65f, 0.0f);
        collide_segment(b, 13.0f, 91.0f, 26.0f, 97.0f, 0.65f, 0.0f);

        // Right slingshot triangle: (104, 76), (104, 91), (91, 97)
        collide_segment(b, 104.0f, 76.0f, 91.0f, 97.0f, 0.85f, 72.0f, &hit_sling_r);
        collide_segment(b, 104.0f, 76.0f, 104.0f, 91.0f, 0.65f, 0.0f);
        collide_segment(b, 104.0f, 91.0f, 91.0f, 97.0f, 0.65f, 0.0f);

        if (hit_sling_l) {
            add_score(50, 20.0f, 86.0f, C_CYAN);
            emit_sparks(b.x, b.y, C_CYAN, 6);
            if (hw_) { hw_->play_sfx(SFX_SLING); hw_->flash_led(0, 0, 255, 255, 0.16f); }
        }
        if (hit_sling_r) {
            add_score(50, 96.0f, 86.0f, C_ORANGE);
            emit_sparks(b.x, b.y, C_ORANGE, 6);
            if (hw_) { hw_->play_sfx(SFX_SLING); hw_->flash_led(1, 255, 140, 0, 0.16f); }
        }

        // Left Kickback Saver near bottom-left rail (x < 13, y > 92)
        if (kickback_armed_ && b.x < 13.0f && b.y > 90.0f && b.vy > 10.0f) {
            kickback_armed_ = false;
            b.vy = -195.0f;
            b.vx = 45.0f;
            add_score(150, 14.0f, 92.0f, C_GREEN, "KICK!");
            emit_sparks(b.x, b.y, C_GREEN, 10);
            show_banner("KICKBACK!", C_GREEN, 1.0f);
            if (hw_) { hw_->play_sfx(SFX_KICKBACK); hw_->flash_led(0, 0, 255, 80, 0.3f); }
        }

        // 3 Pop Bumpers!
        for (int i = 0; i < 3; ++i) {
            auto &bmp = bumpers_[i];
            float dx = b.x - bmp.x;
            float dy = b.y - bmp.y;
            float min_d = BALL_R + bmp.r;
            float dist2 = dx * dx + dy * dy;
            if (dist2 < min_d * min_d && dist2 > 1e-6f) {
                float dist = sqrtf(dist2);
                float nx = dx / dist;
                float ny = dy / dist;
                b.x = bmp.x + nx * (min_d + 0.1f);
                b.y = bmp.y + ny * (min_d + 0.1f);

                float kick = 148.0f + frand01() * 24.0f;
                b.vx = nx * kick;
                b.vy = ny * kick;

                bmp.flash = 0.22f;
                combo_++;
                combo_timer_ = 2.0f;
                add_score(bmp.pts, bmp.x, bmp.y - 8.0f, bmp.color);
                emit_sparks(b.x, b.y, bmp.color, 8);
                if (hw_) {
                    hw_->play_sfx(SFX_BUMPER, combo_);
                    int side = (i == 0) ? 0 : (i == 1 ? 1 : -1);
                    if (i == 0) hw_->flash_led(side, 0, 255, 255, 0.18f);
                    else if (i == 1) hw_->flash_led(side, 255, 0, 220, 0.18f);
                    else hw_->flash_led(side, 255, 220, 0, 0.18f);
                }
            }
        }

        // 3 Left Drop Targets -> clearing all 3 launches MULTIBALL & re-arms kickback!
        for (int i = 0; i < 3; ++i) {
            auto &tgt = targets_[i];
            if (b.x - BALL_R <= tgt.x + 2.5f && b.y >= tgt.y1 && b.y <= tgt.y2) {
                if (tgt.flash <= 0.0f) {
                    tgt.flash = 0.25f;
                    b.vx = fmaxf(fabsf(b.vx), 75.0f);
                    if (!tgt.lit) {
                        tgt.lit = true;
                        add_score(200, tgt.x + 12.0f, (tgt.y1 + tgt.y2) * 0.5f, C_GREEN);
                        emit_sparks(tgt.x + 2.0f, b.y, C_GREEN, 7);
                        if (hw_) { hw_->play_sfx(SFX_TARGET); hw_->flash_led(0, 0, 255, 100, 0.2f); }

                        if (targets_[0].lit && targets_[1].lit && targets_[2].lit) {
                            add_score(500, 35.0f, 60.0f, C_YELLOW, "+500!");
                            targets_[0].lit = targets_[1].lit = targets_[2].lit = false;
                            kickback_armed_ = true;
                            spawn_multiball();
                        }
                    } else {
                        add_score(50, tgt.x + 12.0f, (tgt.y1 + tgt.y2) * 0.5f, C_WHITE);
                        if (hw_) hw_->play_sfx(SFX_TARGET);
                    }
                }
            }
        }

        // 3 Top Rollover Lanes (A-B-C) -> clearing all 3 increases Score Multiplier!
        for (int i = 0; i < 3; ++i) {
            auto &ln = lanes_[i];
            if (ln.cooldown <= 0.0f && fabsf(b.x - ln.x) < 6.0f && fabsf(b.y - ln.y) < 5.5f) {
                ln.cooldown = 0.55f;
                if (!ln.lit) {
                    ln.lit = true;
                    add_score(100, ln.x, ln.y + 8.0f, C_CYAN);
                    if (hw_) { hw_->play_sfx(SFX_LANE); hw_->flash_led(-1, 0, 220, 255, 0.14f); }

                    if (lanes_[0].lit && lanes_[1].lit && lanes_[2].lit) {
                        lanes_[0].lit = lanes_[1].lit = lanes_[2].lit = false;
                        if (multiplier_ < 5) multiplier_++;
                        char mbuf[24];
                        snprintf(mbuf, sizeof(mbuf), "BONUS %dX!", multiplier_);
                        show_banner(mbuf, C_CYAN, 1.3f);
                        add_score(300, 58.0f, 30.0f, C_CYAN, mbuf);
                        if (hw_) hw_->play_sfx(SFX_MULTIBALL);
                    }
                }
            }
        }

        // Flippers collision
        collide_flipper(b, flippers_[0]);
        collide_flipper(b, flippers_[1]);

        // Ball-ball elastic collision (during Multiball)
        for (auto &other : balls_) {
            if (&other <= &b || !other.active || other.in_shooter) continue;
            float dx = other.x - b.x;
            float dy = other.y - b.y;
            float min_d = BALL_R * 2.0f;
            float d2 = dx * dx + dy * dy;
            if (d2 < min_d * min_d && d2 > 1e-6f) {
                float d = sqrtf(d2);
                float nx = dx / d;
                float ny = dy / d;
                float overlap = 0.5f * (min_d - d + 0.05f);
                b.x -= nx * overlap; b.y -= ny * overlap;
                other.x += nx * overlap; other.y += ny * overlap;
                float rvx = other.vx - b.vx;
                float rvy = other.vy - b.vy;
                float rvn = rvx * nx + rvy * ny;
                if (rvn < 0.0f) {
                    float imp = -0.92f * rvn;
                    b.vx -= imp * nx; b.vy -= imp * ny;
                    other.vx += imp * nx; other.vy += imp * ny;
                }
            }
        }

        // Ball Drain!
        if (b.y > H + BALL_R + 2.0f) {
            b.active = false;

            int remaining_active = 0;
            for (const auto &ob : balls_) if (ob.active) remaining_active++;

            if (remaining_active == 0) {
                if (ball_save_timer_ > 0.0f) {
                    // BALL SAVE!
                    ball_save_timer_ = 0.0f;
                    spawn_shooter_ball();
                    show_banner("BALL SAVED!", C_GREEN, 1.3f);
                    if (hw_) {
                        hw_->play_sfx(SFX_BALL_SAVE);
                        hw_->flash_led(-1, 0, 255, 80, 0.35f);
                    }
                } else {
                    balls_left_--;
                    multiplier_ = 1;
                    combo_ = 0;
                    tilt_heat_ = 0.0f;
                    tilt_lock_timer_ = 0.0f;

                    if (balls_left_ > 0) {
                        kickback_armed_ = true;
                        spawn_shooter_ball();
                        char bbuf[24];
                        snprintf(bbuf, sizeof(bbuf), "BALL %d", 4 - balls_left_);
                        show_banner(bbuf, C_ORANGE, 1.2f);
                        if (hw_) {
                            hw_->play_sfx(SFX_DRAIN);
                            hw_->flash_led(-1, 255, 40, 0, 0.35f);
                        }
                    } else {
                        phase_ = GamePhase::GAME_OVER;
                        if (new_record_) {
                            save_high_score();
                            if (hw_) {
                                hw_->play_sfx(SFX_HIGH_SCORE);
                                hw_->set_rainbow(true);
                            }
                        } else if (hw_) {
                            hw_->play_sfx(SFX_GAME_OVER);
                            hw_->flash_led(-1, 255, 0, 40, 0.6f);
                        }
                    }
                }
            }
        }
    }
}

void PinballGame::render(M5Canvas &cv, bool wifi_online) {
    cv.fillScreen(C_BG);

    int ox = (int)roundf(shake_x_);
    int oy = (int)roundf(shake_y_);

    if (phase_ == GamePhase::TITLE) {
        // Subtle animated playfield silhouette
        cv.drawRoundRect(4, 4, 120, 120, 10, 0x2148);
        cv.drawCircle(44, 48, 8, 0x1948);
        cv.drawCircle(84, 48, 8, 0x3888);
        cv.drawCircle(64, 68, 9, 0x31A4);
        // Bouncing demo ball
        cv.fillCircle((int)demo_x_, (int)demo_y_, 3, C_CYAN);
        cv.drawPixel((int)demo_x_ - 1, (int)demo_y_ - 1, C_WHITE);

        // Title logo
        cv.setTextDatum(middle_center);
        cv.setTextSize(2);
        cv.setTextColor(C_MAGENTA);
        cv.drawString("NEON", 65, 29);
        cv.setTextColor(C_CYAN);
        cv.drawString("NEON", 64, 28);

        cv.setTextColor(C_ORANGE);
        cv.drawString("PINBALL", 65, 49);
        cv.setTextColor(C_YELLOW);
        cv.drawString("PINBALL", 64, 48);

        cv.setTextSize(1);
        char hbuf[24];
        snprintf(hbuf, sizeof(hbuf), "BEST %lu", (unsigned long)high_score_);
        cv.setTextColor(C_WHITE);
        cv.drawString(hbuf, 64, 72);

        if (((int)(anim_time_ * 2.5f)) % 2 == 0) {
            cv.setTextColor(C_GREEN);
            cv.drawString("PRESS L/R TO PLAY", 64, 92);
        }

        cv.setTextColor(C_DIM);
        cv.drawString("L+R:FLIP  R-STK:PULL", 64, 107);

        // Bottom hardware status pill
        cv.setTextColor(joy_connected_ ? C_GREEN : C_ORANGE);
        cv.drawString(joy_connected_ ? "JOY OK" : "BTN ONLY", 36, 119);
        cv.setTextColor(wifi_online ? C_CYAN : C_DIM);
        cv.drawString(wifi_online ? "HUB ON" : "OFFLINE", 94, 119);
        return;
    }

    // --- HUD BAR (y = 0..11) ---
    cv.fillRect(0, 0, W, 12, C_HUD_BG);
    cv.drawFastHLine(0, 12, W, C_WALL);

    cv.setTextDatum(middle_left);
    cv.setTextSize(1);
    char sbuf[16];
    snprintf(sbuf, sizeof(sbuf), "%06lu", (unsigned long)score_);
    cv.setTextColor(C_YELLOW);
    cv.drawString(sbuf, 3, 6);

    // Multiplier badge
    if (multiplier_ > 1) {
        char mbuf[20];
        snprintf(mbuf, sizeof(mbuf), "x%d", multiplier_);
        cv.setTextDatum(middle_center);
        cv.setTextColor(C_CYAN);
        cv.drawString(mbuf, 64, 6);
    }

    // Remaining ball dots
    for (int i = 0; i < 3; ++i) {
        int bx = 94 + i * 7;
        if (i < balls_left_) cv.fillCircle(bx, 6, 2, C_WHITE);
        else                 cv.drawCircle(bx, 6, 2, C_DIM);
    }
    // Tiny EspHub Wi-Fi status dot at top-right
    cv.fillCircle(122, 6, 2, wifi_online ? C_GREEN : C_DIM);

    // --- PLAYFIELD WALLS & ARCHES ---
    cv.drawFastVLine((int)FIELD_L + ox, 33 + oy, 64, C_WALL);
    cv.drawFastVLine((int)FIELD_R + ox, 31 + oy, 96, C_WALL);
    cv.drawFastVLine((int)SHOOT_R + ox, 39 + oy, 88, C_WALL);
    cv.drawFastHLine(24 + ox, (int)FIELD_TOP + oy, 75, C_WALL);

    // Top-left & top-right curves (approximated cleanly)
    for (int deg = 180; deg <= 270; deg += 10) {
        float a1 = deg * PI_F / 180.0f;
        float a2 = (deg + 10) * PI_F / 180.0f;
        cv.drawLine((int)(24 + cosf(a1) * 20) + ox, (int)(33 + sinf(a1) * 20) + oy,
                    (int)(24 + cosf(a2) * 20) + ox, (int)(33 + sinf(a2) * 20) + oy, C_WALL_BRIGHT);
    }
    for (int deg = 270; deg <= 360; deg += 10) {
        float a1 = deg * PI_F / 180.0f;
        float a2 = (deg + 10) * PI_F / 180.0f;
        cv.drawLine((int)(98 + cosf(a1) * 26) + ox, (int)(39 + sinf(a1) * 26) + oy,
                    (int)(98 + cosf(a2) * 26) + ox, (int)(39 + sinf(a2) * 26) + oy, C_WALL_BRIGHT);
    }

    // One-way gate indicator at shooter top
    cv.drawLine(112 + ox, 20 + oy, 114 + ox, 30 + oy, C_DIM);

    // Lower funnel guide rails
    cv.drawLine((int)FIELD_L + ox, 96 + oy, 34 + ox, 113 + oy, C_WALL_BRIGHT);
    cv.drawLine((int)FIELD_R + ox, 96 + oy, 83 + ox, 113 + oy, C_WALL_BRIGHT);

    // Kickback indicator on left rail
    if (kickback_armed_) {
        cv.fillRect((int)FIELD_L + 1 + ox, 91 + oy, 3, 5, C_GREEN);
    }

    // Ball Save pulsing LED between flippers
    if (ball_save_timer_ > 0.0f && (((int)(anim_time_ * 10.0f)) % 2 == 0)) {
        cv.fillCircle(58 + ox, 121 + oy, 3, C_GREEN);
    }

    // --- TOP A-B-C ROLLOVER LANES ---
    cv.drawFastVLine(35 + ox, 17 + oy, 11, C_WALL);
    cv.drawFastVLine(51 + ox, 16 + oy, 12, C_WALL);
    cv.drawFastVLine(67 + ox, 16 + oy, 12, C_WALL);
    cv.drawFastVLine(83 + ox, 17 + oy, 11, C_WALL);

    cv.setTextDatum(middle_center);
    for (int i = 0; i < 3; ++i) {
        const auto &ln = lanes_[i];
        int lx = (int)ln.x + ox;
        int ly = (int)ln.y + oy;
        if (ln.lit) {
            cv.fillCircle(lx, ly, 4, C_CYAN);
            cv.setTextColor(C_BG);
        } else {
            cv.drawCircle(lx, ly, 4, C_DIM);
            cv.setTextColor(C_DIM);
        }
        char lstr[2] = { ln.label, 0 };
        cv.drawString(lstr, lx, ly);
    }

    // --- LEFT DROP TARGETS ---
    for (int i = 0; i < 3; ++i) {
        const auto &tgt = targets_[i];
        uint16_t tc = (tgt.flash > 0.0f) ? C_WHITE : (tgt.lit ? C_GREEN : C_RED);
        cv.fillRect((int)FIELD_L + 1 + ox, (int)tgt.y1 + oy, 3, (int)(tgt.y2 - tgt.y1), tc);
    }

    // --- SLINGSHOTS ---
    cv.fillTriangle(13 + ox, 76 + oy, 13 + ox, 91 + oy, 26 + ox, 97 + oy, 0x110A);
    cv.drawTriangle(13 + ox, 76 + oy, 13 + ox, 91 + oy, 26 + ox, 97 + oy, C_CYAN);
    cv.drawLine(14 + ox, 77 + oy, 26 + ox, 96 + oy, C_WHITE);

    cv.fillTriangle(104 + ox, 76 + oy, 104 + ox, 91 + oy, 91 + ox, 97 + oy, 0x2084);
    cv.drawTriangle(104 + ox, 76 + oy, 104 + ox, 91 + oy, 91 + ox, 97 + oy, C_ORANGE);
    cv.drawLine(103 + ox, 77 + oy, 91 + ox, 96 + oy, C_WHITE);

    // --- 3 POP BUMPERS ---
    for (int i = 0; i < 3; ++i) {
        const auto &bmp = bumpers_[i];
        int bx = (int)bmp.x + ox;
        int by = (int)bmp.y + oy;
        int br = (int)bmp.r + (bmp.flash > 0.10f ? 2 : 0);
        if (bmp.flash > 0.0f) {
            cv.drawCircle(bx, by, br + 3, bmp.color);
            cv.fillCircle(bx, by, br, C_WHITE);
            cv.drawCircle(bx, by, br, bmp.color);
        } else {
            cv.fillCircle(bx, by, br, 0x18C6);
            cv.drawCircle(bx, by, br, bmp.color);
            cv.drawCircle(bx, by, br - 2, bmp.color);
            cv.fillCircle(bx, by, 2, C_WHITE);
        }
    }

    // --- VISUAL SPRING PLUNGER IN SHOOTER LANE ---
    int py_top = (int)(118.0f + plunger_pull_ * 8.0f) + oy;
    uint16_t pcol = plunger_pull_ > 0.72f ? C_RED : (plunger_pull_ > 0.35f ? C_YELLOW : C_GREEN);
    cv.fillRect(115 + ox, py_top, 8, 3, pcol);
    for (int y = py_top + 3; y < 127; y += 2) {
        cv.drawFastHLine(116 + ox, y, 6, C_DIM);
    }

    // --- DUAL FLIPPERS ---
    for (int i = 0; i < 2; ++i) {
        const auto &f = flippers_[i];
        float tx = f.px + cosf(f.angle) * f.len;
        float ty = f.py + sinf(f.angle) * f.len;
        uint16_t fc = (tilt_lock_timer_ > 0.0f) ? C_RED : (f.is_left ? C_FLIPPER_L : C_FLIPPER_R);

        // Draw thick tapered capsule
        for (int s = 0; s <= 10; ++s) {
            float k = s / 10.0f;
            int cx = (int)(f.px + (tx - f.px) * k) + ox;
            int cy = (int)(f.py + (ty - f.py) * k) + oy;
            int cr = (int)roundf(f.r_base + k * (f.r_tip - f.r_base));
            cv.fillCircle(cx, cy, cr, fc);
        }
        cv.fillCircle((int)f.px + ox, (int)f.py + oy, 1, C_WHITE);
    }

    // --- SPARK PARTICLES ---
    for (const auto &s : sparks_) {
        if (s.active) {
            cv.fillRect((int)s.x + ox, (int)s.y + oy, 2, 2, s.color);
        }
    }

    // --- PINBALLS WITH MOTION TRAIL ---
    for (const auto &b : balls_) {
        if (!b.active) continue;
        if (b.trail_valid) {
            for (int t = 3; t >= 1; --t) {
                uint16_t tc = (t == 1) ? 0x6B6D : 0x3186;
                cv.fillCircle((int)b.trail_x[t] + ox, (int)b.trail_y[t] + oy, 2, tc);
            }
        }
        int bx = (int)roundf(b.x) + ox;
        int by = (int)roundf(b.y) + oy;
        cv.fillCircle(bx, by, (int)roundf(BALL_R), 0xCE79); // bright chrome silver
        cv.drawCircle(bx, by, (int)roundf(BALL_R), C_WHITE);
        cv.drawPixel(bx - 1, by - 1, C_WHITE); // specular highlight
    }

    // --- FLOATING SCORE POPUPS ---
    cv.setTextDatum(middle_center);
    for (const auto &p : popups_) {
        if (p.active) {
            cv.setTextColor(p.color);
            cv.drawString(p.text, (int)p.x + ox, (int)p.y + oy);
        }
    }

    // --- CENTER EVENT BANNER ---
    if (banner_timer_ > 0.0f) {
        cv.fillRoundRect(16, 76, 86, 16, 4, 0x0000);
        cv.drawRoundRect(16, 76, 86, 16, 4, banner_color_);
        cv.setTextDatum(middle_center);
        cv.setTextColor(banner_color_);
        cv.drawString(banner_text_, 59, 84);
    }

    // --- GAME OVER OVERLAY ---
    if (phase_ == GamePhase::GAME_OVER) {
        cv.fillRoundRect(10, 26, 108, 78, 6, 0x0823);
        cv.drawRoundRect(10, 26, 108, 78, 6, new_record_ ? C_YELLOW : C_MAGENTA);

        cv.setTextDatum(middle_center);
        cv.setTextColor(new_record_ ? C_YELLOW : C_RED);
        cv.drawString(new_record_ ? "NEW RECORD!" : "GAME OVER", 64, 39);

        char buf[24];
        snprintf(buf, sizeof(buf), "SCORE %lu", (unsigned long)score_);
        cv.setTextColor(C_WHITE);
        cv.drawString(buf, 64, 56);

        snprintf(buf, sizeof(buf), "BEST  %lu", (unsigned long)high_score_);
        cv.setTextColor(C_CYAN);
        cv.drawString(buf, 64, 70);

        if (((int)(anim_time_ * 2.5f)) % 2 == 0) {
            cv.setTextColor(C_GREEN);
            cv.drawString("PRESS L/R AGAIN", 64, 90);
        }
    }
}

PinballStats PinballGame::stats() const {
    PinballStats st;
    st.phase = phase_;
    st.score = score_;
    st.high_score = high_score_;
    st.balls_left = balls_left_;
    st.multiplier = multiplier_;
    st.inverted_180 = inverted_180_;
    st.joy_connected = joy_connected_;
    int active = 0;
    for (const auto &b : balls_) if (b.active) active++;
    st.active_balls = active;
    st.multiball = active >= 2;
    return st;
}
