#pragma once
// The NES console (nes.h) as one of the app's machines: controls in, picture, sound at the
// app's 48 kHz, and save states.
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/ghost.h"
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
    void record_tiles(bool on) override;
    bool splits_sound() const override { return known_sound_; }
    void set_sound_mix(float music, float effects) override {
        if (known_sound_) nes_->set_sound_mix(music, effects);
    }
    std::int64_t clock_hz() const override { return nes_->pal() ? kPalMasterHz : kMasterHz; }
    std::int64_t frame_ticks() const override { return nes_->pal() ? kPalFrameMasterClocks : kFrameMasterClocks; }
    int players() const override { return 4; }  // through the Four Score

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
    const std::string& folder() const { return folder_; }  // the cartridge's saves' folder: "nes-usa"
    // This dump has been played through the port's tests. Others may run the game at another
    // pace, so their times and winnings stay off the leaderboards.
    bool checked() const { return checked_; }
    bool ranked() const { return ranked_; }
    // The code in this cartridge uses the addresses of nes_ram.h (nes_marks.h). Without it the
    // game plays, but nothing can be read from its RAM: no rumble, achievements or Time Trial.
    bool map_known() const { return map_known_; }
    const ram::Screens& screens() const { return screens_; }
    const std::vector<std::uint8_t>& prg() const { return nes_->prg(); }
    // Recompiled code for the CPU, or nullptr; see Nes::set_runtime.
    void set_runtime(recomp::m65::Runtime* rt) { nes_->set_runtime(rt); }
    // The title and the demo, until Start brings up the choice of players.
    bool attract_mode() const { return map_known_ ? nes_->ram()[ram::kPlaying] == 0 && !choosing_ : !started_; }

    // The choice of one to four players is up, for a player: it takes Start, and no other button.
    bool choosing_players() const { return nes_->ram()[ram::kPlaying] == 0 && choosing_; }

    // A player's controls as pad bits (see Nes::set_pad). Gas is A and nitro is B; nitro
    // presses A too, since A is also the game's confirm button and nitro is the arcade's
    // pick button. Not in a race, where A is only the gas. Coin presses Start.
    static std::uint8_t pad_bits(const PlayerInput& p, bool coin, bool racing = false);

    // Time Trial: the console from power-on to the start line of a new game's first race, run
    // on `layout` (0-7) that way round, red alone. trial_begin switches the console off and on
    // and sets the first entry of the game's list of races; each trial_frame runs a frame with
    // the presses that get there (one player, the first of each menu) and returns true on the
    // start line, with the list put back. From then on run_frame keeps the other three trucks
    // away: taken as players with nobody at their pads, so the computer doesn't drive them,
    // and held still at Y 0, off the track, where the game doesn't draw a truck. autopilot
    // gives red to the computer instead (for tests: it finishes on its own).
    bool trial_known() const;  // the list of races is known, and looks like one
    void trial_begin(int layout, bool reverse, bool autopilot = false);
    bool trial_frame();
    void trial_reset();  // out of a trial: the list put back, the console switched off and on
    // Where truck d (0-3) is in the picture now shown and what it looks like, from the
    // sprites. False when it isn't drawn.
    bool truck_picture(int d, GhostLook& look, int& x, int& y) const;
    // For HD scenes: the view in the scene.txt of track t's scene is kSceneView + t (0-7).
    static constexpr std::uint64_t kSceneView = 0x4e45530000000000ull;
    static constexpr int kSceneTop = 52;  // the lap boards above this line stay as the game draws them
    // The tracks (0-7) of the race now and of the next two, by the ROM's list of races; -1
    // where it can't say.
    std::array<int, 3> coming_tracks() const;

private:
    void fill_scene();
    void read_marks(const std::vector<std::uint8_t>& prg);
    void update_frame();
    void trial_list_back();
    void trial_park();

    struct Trial {
        int frame = 0;
        int list_byte = -1;  // the list's first entry, while it is changed
        bool racing = false;
        bool autopilot = false;
    } trial_;
    std::vector<std::uint8_t> power_on_;  // the state at power-on, so every trial starts alike

    std::unique_ptr<Nes> nes_;
    std::string title_;
    std::string sha1_, folder_;
    bool checked_ = false, ranked_ = false, map_known_ = false;
    ram::Screens screens_;
    std::size_t race_table_ = 0;  // the list of races, in the ROM
    std::size_t directions_ = 0;  // the angle the game moves a truck at for each facing, in the ROM; 0: not found
    bool recording_ = false;      // record_tiles: an HD pack is in use
    // Each truck as the last frame left it: the sprites on the screen are drawn from it.
    struct Seen {
        int x = 0, y = 0, h = 0, ground = 0, facing = 0;
        float pitch = 0;
        int back_x[4] = {}, back_y[4] = {}, back_h[4] = {};  // the frames before, for its pitch
        int frames = 0;
    };
    std::array<Seen, ram::kTrucks> seen_{};
    bool started_ = false;  // Start has been pressed (for attract_mode without the map)
    FrameBuffer fb_;
    bool known_sound_ = false;  // the game's sound program is the one the RAM map knows
    // The demo brings up the choice of players too: it is a player's when Start was pressed
    // just before. For the menus only, so not in the save states.
    bool choosing_ = false;
    int start_pressed_ = 0;  // frames left in which the choice coming up is a player's
};

// The console's 64 colours under each of its 8 emphasis settings (emphasis << 6 | colour) as
// 0x00RRGGBB, worked out from the signal it puts on the aerial lead.
const std::array<std::uint32_t, 512>& palette_rgb();

} // namespace offroad::nes
