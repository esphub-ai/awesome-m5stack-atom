#pragma once

#include <cstdint>
#include "ble_proto.hpp"

namespace remote {

enum class BleState : uint8_t {
    INIT = 0,
    SCANNING,
    CONNECTING,
    DISCOVERING,
    READY,
};

class BleCentralClient {
public:
    void init();
    BleState state() const;
    bool is_ready() const { return state() == BleState::READY; }
    int8_t last_rssi() const;

    bool send_ctrl(const grok_ble::CtrlPacket &pkt);
    bool get_status(grok_ble::StatusPacket &out) const;
};

}  // namespace remote
