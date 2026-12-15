#pragma once
// The NES console (nes.h) as one of the app's machines: controls in, picture, sound at the
// app's 48 kHz, and save states.
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "machine/machine.h"
#include "machine/nes/nes.h"
#include "machine/nes/nes_ram.h"

namespace offroad::nes {

class NesMachine : public Machine {
public:
    explicit NesMachine(Cartridge cart);

    const char* name() const override { return "NES"; }
    void run_frame(const MachineInputs& in) override;
    const FrameBuffer& frame() const override { return fb_; }
    std::uint64_t frame_number() const override { return nes_->frame(); }

    void drain_audio(std::vector<float>& out) override;
    std::int64_t clock_hz() const override { return kMasterHz; }
    std::int64_t frame_ticks() const override { return kFrameMasterClocks; }
    // The console takes four through the Four Score, the app three for now.
    int players() const override { return 3; }

    bool save_state(std::vector<std::uint8_t>& out) override;
    bool load_state(const std::uint8_t* data, std::size_t size) override;
    std::uint64_t sync_hash() const override {
        std::uint64_t h = 1469598103934665603ull;  // FNV-1a over work RAM
        for (const std::uint8_t b : nes_->ram()) h = (h ^ b) * 1099511628211ull;
        return h;
    }

    const Nes& console() const { return *nes_; }
    void reset() { nes_->reset(); }
    const std::string& title() const { return title_; }
    const std::vector<std::uint8_t>& prg() const { return nes_->prg(); }
    // Recompiled code for the CPU, or nullptr; see Nes::set_runtime.
    void set_runtime(recomp::m65::Runtime* rt) { nes_->set_runtime(rt); }
    // The title and the demo, until Start brings up the choice of players.
    bool attract_mode() const { return nes_->ram()[ram::kPlaying] == 0 && !choosing_; }

    // A player's controls as pad bits (see Nes::set_pad). Gas is A and nitro is B; nitro
    // presses A too, since A is also the game's confirm button and nitro is the arcade's
    // pick button. Coin presses Start.
    static std::uint8_t pad_bits(const PlayerInput& p, bool coin);

private:
    void update_frame();

    std::unique_ptr<Nes> nes_;
    std::string title_;
    std::string sha1_;
    FrameBuffer fb_;
    // The demo brings up the choice of players too: it is a player's when Start was pressed
    // just before. For the menus only, so not in the save states.
    bool choosing_ = false;
    int start_pressed_ = 0;  // frames left in which the choice coming up is a player's
};

// The console's 64 colours under each of its 8 emphasis settings (emphasis << 6 | colour) as
// 0x00RRGGBB, worked out from the signal it puts on the aerial lead.
const std::array<std::uint32_t, 512>& palette_rgb();

} // namespace offroad::nes
