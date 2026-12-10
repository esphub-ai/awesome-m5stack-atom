#pragma once

#include <cstdint>

namespace grok_ble {

static constexpr const char *kDeviceName = "StackChan-Grok";

static constexpr uint8_t kSvcUuid128[16] = {
    0x10, 0x8d, 0x0f, 0xc2, 0x74, 0x5b, 0x1e, 0x9a,
    0x92, 0x4f, 0x3b, 0x7c, 0x01, 0x00, 0xe5, 0xa8,
};

static constexpr uint8_t kCtrlChrUuid128[16] = {
    0x10, 0x8d, 0x0f, 0xc2, 0x74, 0x5b, 0x1e, 0x9a,
    0x92, 0x4f, 0x3b, 0x7c, 0x02, 0x00, 0xe5, 0xa8,
};

static constexpr uint8_t kStatusChrUuid128[16] = {
    0x10, 0x8d, 0x0f, 0xc2, 0x74, 0x5b, 0x1e, 0x9a,
    0x92, 0x4f, 0x3b, 0x7c, 0x03, 0x00, 0xe5, 0xa8,
};

static constexpr uint8_t kCtrlMagic   = 0xA5;
static constexpr uint8_t kStatusMagic = 0x5A;
static constexpr uint8_t kProtoVer    = 1;

enum BtnBits : uint8_t {
    BTN_WINK_LEFT   = (1u << 0),
    BTN_WINK_RIGHT  = (1u << 1),
    BTN_MANUAL_MODE = (1u << 2),
    BTN_L3_HELD     = (1u << 3),
    BTN_R3_HELD     = (1u << 4),
};

enum ActionCmd : uint8_t {
    ACT_NONE          = 0,
    ACT_BLINK         = 1,
    ACT_NOD           = 2,
    ACT_BOUNCE_WIGGLE = 3,
    ACT_CENTER_HOME   = 4,
    ACT_EXPR_PREV     = 5,
    ACT_EXPR_NEXT     = 6,
};

enum ExpressionId : uint8_t {
    EXPR_IDLE      = 0,
    EXPR_HAPPY     = 1,
    EXPR_WORKING   = 2,
    EXPR_THINKING  = 3,
    EXPR_CELEBRATE = 4,
    EXPR_SURPRISED = 5,
    EXPR_ALERT     = 6,
    EXPR_NOTIFY    = 7,
    EXPR_SLEEPING  = 8,
    EXPR_COUNT     = 9,
};

static inline const char *expression_name(uint8_t id) {
    static const char *kNames[EXPR_COUNT] = {
        "IDLE", "HAPPY", "WORKING", "THINKING", "CELEBRATE",
        "SURPRISED", "ALERT", "NOTIFY", "SLEEPING",
    };
    return (id < EXPR_COUNT) ? kNames[id] : "UNKNOWN";
}

struct __attribute__((packed)) CtrlPacket {
    uint8_t magic;
    uint8_t version;
    uint8_t seq;
    int8_t  pan_x;
    int8_t  tilt_y;
    int8_t  gaze_x;
    int8_t  gaze_y;
    uint8_t buttons;
    uint8_t expr_cmd;
    uint8_t action_cmd;
    uint8_t action_seq;
    uint8_t checksum;
};

struct __attribute__((packed)) StatusPacket {
    uint8_t magic;
    uint8_t version;
    uint8_t expr_id;
    uint8_t flags;
    int8_t  yaw_deg;
    int8_t  pitch_deg;
    uint8_t battery_pct;
    uint8_t checksum;
};

static inline uint8_t xor_checksum(const uint8_t *data, int len) {
    uint8_t x = 0;
    for (int i = 0; i < len; ++i) x ^= data[i];
    return x;
}

static inline bool validate_ctrl(const CtrlPacket &p) {
    if (p.magic != kCtrlMagic || p.version != kProtoVer) return false;
    return p.checksum == xor_checksum(reinterpret_cast<const uint8_t *>(&p), sizeof(CtrlPacket) - 1);
}

static inline void finalize_ctrl(CtrlPacket &p) {
    p.magic = kCtrlMagic;
    p.version = kProtoVer;
    p.checksum = xor_checksum(reinterpret_cast<const uint8_t *>(&p), sizeof(CtrlPacket) - 1);
}

static inline bool validate_status(const StatusPacket &p) {
    if (p.magic != kStatusMagic || p.version != kProtoVer) return false;
    return p.checksum == xor_checksum(reinterpret_cast<const uint8_t *>(&p), sizeof(StatusPacket) - 1);
}

static inline void finalize_status(StatusPacket &p) {
    p.magic = kStatusMagic;
    p.version = kProtoVer;
    p.checksum = xor_checksum(reinterpret_cast<const uint8_t *>(&p), sizeof(StatusPacket) - 1);
}

}  // namespace grok_ble
