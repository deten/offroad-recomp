#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "core/machine_timing.h"

namespace offroad {

// Inputs as the cabinet sees them, sampled once per emulated frame.
struct PlayerInput {
    float dial_counts = 0.0f;   // steering: relative encoder movement this frame (+ = right)
    std::uint8_t pedal = 0;     // gas: 0..255
    bool nitro = false;
};

struct MachineInputs {
    PlayerInput player[3];
    bool coin[3] = {false, false, false};
    bool service = false;
};

// The machine's output for one frame, exactly as the hardware composes it:
// 10-bit pens (background d0-d5, VRAM foreground d6-d9) into a 1024-entry palette.
struct FrameBuffer {
    static constexpr int kWidth = timing::kScreenWidth;
    static constexpr int kHeight = timing::kScreenHeight;
    std::array<std::uint16_t, kWidth * kHeight> pens{};
    std::array<std::uint32_t, 1024> palette{};  // 0x00RRGGBB
};

// Palette RAM byte -> colour. MAME: palette_device::BGR_233 (R = bits 0-2, G = 3-5, B = 6-7).
std::uint32_t bgr233_to_xrgb(std::uint8_t v);

class Machine {
public:
    virtual ~Machine() = default;
    virtual const char* name() const = 0;
    virtual void run_frame(const MachineInputs& in) = 0;
    virtual const FrameBuffer& frame() const = 0;
    virtual std::uint64_t frame_number() const = 0;

    // Non-volatile memory (EEPROM, battery RAM) kept in the user's data folder.
    // save_nvram only writes when something changed since the last save.
    virtual void load_nvram(const std::filesystem::path& /*dir*/) {}
    virtual void save_nvram(const std::filesystem::path& /*dir*/) {}

    // Audio produced so far, mono float at kAudioRate; appended to `out`.
    static constexpr int kAudioRate = 48000;
    virtual void drain_audio(std::vector<float>& /*out*/) {}

    // Save states: the whole machine at a frame boundary. load_state returns false, and
    // changes nothing, when the data isn't a state of this machine and build.
    virtual bool save_state(std::vector<std::uint8_t>& /*out*/) { return false; }
    virtual bool load_state(const std::uint8_t* /*data*/, std::size_t /*size*/) { return false; }
};

} // namespace offroad
