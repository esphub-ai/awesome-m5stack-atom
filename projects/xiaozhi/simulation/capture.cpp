// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
#include <opus/opus.h>
#include "device_state_machine.h"
#include "ogg_demuxer.h"
#include "config.h"
#include "esp_log.h"

enum ListeningMode { kListeningModeAutoStop };
enum PowerSaveLevel { PERFORMANCE };
enum { kAbortReasonNone };
constexpr const char *TAG = "Application";
struct Board {
    static Board& GetInstance() { static Board board; return board; }
    void SetPowerSaveLevel(PowerSaveLevel) {}
};
struct Application {
    DeviceStateMachine state;
    struct Protocol {
        bool open = false;
        bool reject_next = false;
        bool IsAudioChannelOpened() const { return open; }
        bool OpenAudioChannel() {
            if (reject_next) { reject_next = false; puts("transport | simulated reply: unavailable"); return false; }
            puts("transport | local channel opened");
            return open = true;
        }
        void CloseAudioChannel() { open = false; }
    } transport;
    Protocol *protocol_ = &transport;
    struct Audio {
        void EnableAudioTesting(bool enabled) { printf("audio | test mode %s\n", enabled ? "on" : "off"); }
    } audio_service_;
    ListeningMode listening_mode_ = kListeningModeAutoStop;
    static Application& GetInstance() { static Application app; return app; }
    DeviceState GetDeviceState() const { return state.GetState(); }
    void SetDeviceState(DeviceState s) { if (!state.TransitionTo(s)) std::exit(2); }
    void Schedule(std::function<void()> task) { task(); }
    void StopNotification() { SetDeviceState(kDeviceStateIdle); }
    void AbortSpeaking(int) { SetDeviceState(kDeviceStateIdle); }
    ListeningMode GetDefaultListeningMode() { return kListeningModeAutoStop; }
    void ToggleChatState() { HandleToggleChatEvent(); }
    void HandleToggleChatEvent();
    void ContinueOpenAudioChannel(ListeningMode);
    void SetListeningMode(ListeningMode);
};
#include "application_paths.inc"
struct SimBoard {
    struct Button {
        std::function<void()> callback;
        void OnClick(std::function<void()> fn) { callback = fn; }
    } boot_button_;
    void EnterWifiConfigMode() { Application::GetInstance().SetDeviceState(kDeviceStateWifiConfiguring); }
#include "board_button.inc"
};
int main(int argc, char **argv) {
    if (argc != 2) return 1;
    auto& app = Application::GetInstance();
    SimBoard board;
    board.InitializeButtons();
    puts("[setup]");
    app.SetDeviceState(kDeviceStateStarting);
    board.boot_button_.callback();
    board.boot_button_.callback();
    board.boot_button_.callback();
    app.SetDeviceState(kDeviceStateActivating);
    app.SetDeviceState(kDeviceStateIdle);
#ifdef SIM_RETRY
    puts("[retry]");
    app.transport.reject_next = true;
    board.boot_button_.callback();
    if (app.GetDeviceState() != kDeviceStateIdle) return 6;
#endif
    puts("[conversation]");
    board.boot_button_.callback();
    if (app.GetDeviceState() != kDeviceStateListening) return 2;
    app.SetDeviceState(kDeviceStateSpeaking); // mock service sends playback event
    puts("[playback]");
    int err;
    auto *decoder = opus_decoder_create(AUDIO_OUTPUT_SAMPLE_RATE, 1, &err);
    if (err != OPUS_OK) return 3;
    std::ifstream clip(argv[1], std::ios::binary);
    std::vector<uint8_t> ogg(std::istreambuf_iterator<char>(clip), {});
    std::ofstream output("audio.pcm", std::ios::binary);
    OggDemuxer demux;
    size_t packets = 0, samples = 0;
    demux.OnPacket([&](const uint8_t* data, int, int, size_t size) {
        opus_int16 pcm[5760];
        int n = opus_decode(decoder, data, size, pcm, 5760, 0);
        if (n <= 0) std::exit(4);
        output.write(reinterpret_cast<const char*>(pcm), n * sizeof(*pcm));
        ++packets;
        samples += n;
    });
    for (size_t pos = 0; pos < ogg.size(); pos += 127)
        demux.Process(ogg.data() + pos, std::min(size_t(127), ogg.size() - pos));
    if (!demux.Finish() || !packets) return 5;
    printf("OggDemuxer | %zu Opus packets\n", packets);
    printf("PCM | %zu samples at %d Hz\n", samples, AUDIO_OUTPUT_SAMPLE_RATE);
    app.SetDeviceState(kDeviceStateIdle);
    opus_decoder_destroy(decoder);
}
