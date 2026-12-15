#pragma once
// The SNES console (snes.h) as one of the app's machines: controls in, picture, stereo sound
// at the app's 48 kHz, and save states.
#include <cstdint>
#include <memory>
#include <vector>

#include "core/ghost.h"
#include "machine/machine.h"
#include "machine/snes/snes.h"

namespace offroad::snes {

class SnesMachine : public Machine {
public:
    explicit SnesMachine(Cartridge cart);

    const char* name() const override { return "SNES"; }
    void run_frame(const MachineInputs& in) override;
    const FrameBuffer& frame() const override { return fb_; }
    std::uint64_t frame_number() const override { return snes_->frame(); }

    void drain_audio(std::vector<float>& out) override;
    int audio_channels() const override { return 2; }
    bool splits_sound() const override { return snes_->apu().splits_sound(); }
    void set_sound_mix(float music, float effects) override { snes_->set_sound_mix(music, effects); }
    std::int64_t clock_hz() const override { return kMasterHz; }
    std::int64_t frame_ticks() const override { return std::int64_t(kDotsPerLine) * kLinesPerFrame; }
    int players() const override { return 2; }

    bool save_state(std::vector<std::uint8_t>& out) override;
    bool load_state(const std::uint8_t* data, std::size_t size) override;
    void record_tiles(bool on) override { snes_->record_tiles(on); }
    std::uint64_t sync_hash() const override {
        std::uint64_t h = 1469598103934665603ull;  // FNV-1a over work RAM
        for (const std::uint8_t b : snes_->wram()) h = (h ^ b) * 1099511628211ull;
        return h;
    }

    const Snes& console() const { return *snes_; }
    // Recompiled code for the CPU, or nullptr; see Snes::set_runtime.
    void set_runtime(recomp::w65::Runtime* rt) { snes_->set_runtime(rt); }
    const std::vector<std::uint8_t>& rom() const { return snes_->rom(); }
    // The title, high scores, credits, demo race and the "push Select" screen: no driver has
    // joined yet. $7E:0558 is 0 through all of those and 1 from a driver joining (seen on the
    // USA dump; docs/phase0-research.md §14.4).
    bool attract_mode() const { return snes_->wram()[0x0558] == 0; }
    const std::string& title() const { return title_; }

    // A player's controls as SNES pad bits. Gas is B and nitro is Y; nitro presses B too,
    // since B is also the game's confirm button and nitro is the arcade's pick button.
    // Coin presses Start and Select: Start begins at the title and pauses, Select joins.
    static std::uint16_t pad_bits(const PlayerInput& p, bool coin);

    // Time Trial: the console from its reset button to the start line of a new game's first
    // race, run on `layout` (0-15) that way round, driver 1 alone. trial_begin resets the
    // console and sets the race table's first entry (data at $00:8216: the game zeroes the
    // race number and looks it up in the same frame, so RAM can't pick the first race);
    // each trial_frame runs a frame with the presses that get there (joining, a name, the
    // Speed Shop) and returns true on the start line, with the table put back and the other
    // trucks parked. trial_park, after each frame of the race, keeps them parked: taken as
    // players, so the computer's steering skips them, and held still far off the track,
    // where nothing meets them and they're drawn past the screen's right edge. autopilot
    // gives driver 1's truck to the computer instead (for tests: it finishes on its own).
    void trial_begin(int layout, bool reverse, bool autopilot = false);
    bool trial_frame();
    void trial_park();
    void trial_end();  // puts the table back if the start line wasn't reached
    void trial_reset() {  // out of a trial: the table put back, the reset button pressed
        trial_end();
        snes_->reset();
    }
    // The first race number that runs `layout` (0-15) that way round; -1 when none does
    // (Boulder Hill never runs in reverse).
    int race_for(int layout, bool reverse) const;
    // Driver d's truck as the next frame draws it (its sprite), for Time Trial's ghost; false
    // when it can't be found.
    bool truck_picture(int d, GhostLook& look, int& x, int& y) const;
    std::uint8_t wram(int addr) const { return snes_->wram()[std::size_t(addr) & 0x1ffff]; }

private:
    void update_frame();

    std::unique_ptr<Snes> snes_;
    struct Trial {
        int frame = 0, joined = -1;
        int table_byte = -1;  // the table's first entry, while it is changed
        bool autopilot = false;
    } trial_;
    std::string title_;
    std::string sha1_;
    FrameBuffer fb_;
    std::vector<std::int16_t> pcm_;  // 32 kHz stereo from the sound unit
    // 32 kHz to 48 kHz: three samples out for every two in, by linear interpolation.
    std::int16_t last_[2] = {0, 0};
    int phase_ = 0;  // where the next output sample is, in thirds of an input sample after last_
};

} // namespace offroad::snes
