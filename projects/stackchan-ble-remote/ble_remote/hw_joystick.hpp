#pragma once

#include <cstdint>

struct JoyInput {
    bool connected = false;
    uint16_t raw_j1x = 2048, raw_j1y = 2048;
    uint16_t raw_j2x = 2048, raw_j2y = 2048;

    // Normalized [-1.0, +1.0] after center calibration & deadzone
    float left_x = 0.0f;
    float left_y = 0.0f;
    float right_x = 0.0f;
    float right_y = 0.0f;

    // Raw buttons (already orientation-adjusted)
    bool btn_left = false;
    bool btn_right = false;
    bool btn_left_stick = false;
    bool btn_right_stick = false;
    bool btn_screen = false;

    // Edge triggers (true on rising press frame)
    bool btn_left_pressed = false;
    bool btn_right_pressed = false;
    bool btn_screen_pressed = false;

    uint16_t bat1_mv = 0;
    uint16_t bat2_mv = 0;
};

enum SoundEffect {
    SFX_NONE = 0,
    SFX_FLIPPER,
    SFX_BUMPER,
    SFX_SLING,
    SFX_TARGET,
    SFX_LANE,
    SFX_PLUNGER_TICK,
    SFX_LAUNCH,
    SFX_MULTIBALL,
    SFX_KICKBACK,
    SFX_BALL_SAVE,
    SFX_NUDGE,
    SFX_TILT,
    SFX_DRAIN,
    SFX_GAME_OVER,
    SFX_HIGH_SCORE,
    SFX_START,
};

class AtomJoystickHW {
public:
    void init();
    void poll(JoyInput &out, bool inverted_180, uint32_t dt_ms);

    // Buzzer
    void set_muted(bool muted);
    bool is_muted() const { return muted_; }
    void play_sfx(SoundEffect sfx, int param = 0);

    // WS2812C LEDs (index 0 = left, 1 = right)
    void flash_led(int side, uint8_t r, uint8_t g, uint8_t b, float duration_s = 0.16f);
    void set_rainbow(bool enable);

private:
    bool i2c_inited_ = false;
    bool connected_ = false;
    uint32_t last_probe_ms_ = 0;
    uint32_t last_bat_ms_ = 0;
    uint16_t bat1_mv_ = 0;
    uint16_t bat2_mv_ = 0;

    float c1x_ = 2048.0f, c1y_ = 2048.0f;
    float c2x_ = 2048.0f, c2y_ = 2048.0f;

    bool prev_left_ = false;
    bool prev_right_ = false;
    bool prev_screen_ = false;

    // Buzzer sequencer
    bool muted_ = false;
    bool buzzer_inited_ = false;
    struct ToneNote {
        uint16_t freq;
        uint16_t ms;
    };
    static constexpr int MAX_NOTES = 16;
    ToneNote notes_[MAX_NOTES];
    int note_head_ = 0;
    int note_tail_ = 0;
    int note_rem_ms_ = 0;
    void queue_note(uint16_t freq, uint16_t ms);
    void clear_notes();
    void update_buzzer(uint32_t dt_ms);
    void set_buzzer_freq(uint16_t freq);

    // LED state
    struct LedState {
        float r = 0, g = 0, b = 0;
        float timer = 0, duration = 0.16f;
    };
    LedState leds_[2];
    bool rainbow_ = false;
    float rainbow_phase_ = 0.0f;
    void *strip_ = nullptr;
    void update_leds(bool inverted_180, uint32_t dt_ms);

    bool probe_and_calibrate();
    static float norm_axis(uint16_t raw, float center);
};
