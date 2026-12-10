#pragma once

#include <cstdint>
#include <M5GFX.h>
#include "hw_joystick.hpp"

enum class GamePhase {
    TITLE,
    PLAYING,
    GAME_OVER,
};

struct PinballStats {
    GamePhase phase = GamePhase::TITLE;
    uint32_t score = 0;
    uint32_t high_score = 0;
    int balls_left = 3;
    int active_balls = 0;
    int multiplier = 1;
    bool multiball = false;
    bool inverted_180 = false;
    bool joy_connected = false;
};

class PinballGame {
public:
    void init(AtomJoystickHW *hw);
    void update(const JoyInput &in, float dt);
    void render(M5Canvas &cv, bool wifi_online);

    void reset_high_score();
    void toggle_rotation();
    bool is_inverted_180() const { return inverted_180_; }
    PinballStats stats() const;

private:
    static constexpr int W = 128;
    static constexpr int H = 128;
    static constexpr int MAX_BALLS = 3;
    static constexpr int MAX_SPARKS = 28;
    static constexpr int MAX_POPUPS = 6;
    static constexpr float BALL_R = 3.2f;

    struct Ball {
        bool active = false;
        bool in_shooter = false;
        float x = 0, y = 0;
        float vx = 0, vy = 0;
        float trail_x[4] = {};
        float trail_y[4] = {};
        bool trail_valid = false;
    };

    struct Bumper {
        float x, y, r;
        uint16_t color;
        int pts;
        float flash;
    };

    struct Target {
        float x, y1, y2;
        bool lit;
        float flash;
    };

    struct Lane {
        float x, y;
        char label;
        bool lit;
        float cooldown;
    };

    struct Flipper {
        float px, py;
        float len;
        float r_base, r_tip;
        float rest_angle;
        float active_angle;
        float angle;
        float prev_angle;
        float omega;
        bool is_left;
        bool pressed;
    };

    struct Spark {
        bool active = false;
        float x, y, vx, vy;
        float life, max_life;
        uint16_t color;
    };

    struct Popup {
        bool active = false;
        float x, y;
        float life;
        char text[32];
        uint16_t color;
    };

    AtomJoystickHW *hw_ = nullptr;
    GamePhase phase_ = GamePhase::TITLE;

    uint32_t score_ = 0;
    uint32_t high_score_ = 0;
    bool new_record_ = false;
    int balls_left_ = 3;
    int multiplier_ = 1;
    int combo_ = 0;
    float combo_timer_ = 0.0f;

    bool kickback_armed_ = true;
    float ball_save_timer_ = 0.0f;

    // Plunger state
    float plunger_pull_ = 0.0f;      // 0..1
    float plunger_peak_ = 0.0f;
    bool plunger_holding_btn_ = false;
    int last_plunger_tick_ = 0;

    // Nudge & Tilt
    float shake_x_ = 0.0f, shake_y_ = 0.0f;
    float shake_timer_ = 0.0f;
    float nudge_cooldown_ = 0.0f;
    float tilt_heat_ = 0.0f;
    float tilt_lock_timer_ = 0.0f;

    // Banner flash text
    char banner_text_[32] = {};
    float banner_timer_ = 0.0f;
    uint16_t banner_color_ = 0xFFFF;

    // Rotation toggle combo hold
    float rot_hold_timer_ = 0.0f;
    bool inverted_180_ = false;

    // Title demo ball
    float demo_x_ = 58.0f, demo_y_ = 48.0f, demo_vx_ = 55.0f, demo_vy_ = 42.0f;
    float anim_time_ = 0.0f;
    bool joy_connected_ = false;

    Ball balls_[MAX_BALLS];
    Bumper bumpers_[3];
    Target targets_[3];
    Lane lanes_[3];
    Flipper flippers_[2];
    Spark sparks_[MAX_SPARKS];
    Popup popups_[MAX_POPUPS];

    void load_nvs();
    void save_high_score();
    void save_rotation();

    void start_new_game();
    void spawn_shooter_ball();
    void spawn_multiball();
    void reset_table_elements();

    void step_physics(float dt);
    void collide_segment(Ball &b, float x1, float y1, float x2, float y2,
                         float restitution, float extra_kick, bool *hit_out = nullptr);
    void collide_flipper(Ball &b, const Flipper &f);
    void add_score(int base_pts, float x, float y, uint16_t color, const char *custom_label = nullptr);
    void emit_sparks(float x, float y, uint16_t color, int count);
    void show_banner(const char *txt, uint16_t color, float dur = 1.4f);
    void apply_nudge(float nx, float ny);
};
