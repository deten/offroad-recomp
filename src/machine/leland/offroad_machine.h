#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "audio/mixer.h"
#include "core/ghost.h"
#include "core/romset.h"
#include "cpu/z80/z80.h"
#include "recomp/codemap.h"

namespace offroad::recomp { class Runtime; }
#include "machine/leland/ay8910.h"
#include "machine/leland/eeprom_93c46.h"
#include "machine/leland/offroad_ram.h"
#include "machine/leland/sound_board.h"
#include "machine/machine.h"
#include "track/custom_track.h"

namespace offroad::leland {

// Cinematronics/Leland "Redline"-class main board running Super Off-Road (rev 4).
//
// Hardware model (cross-checked against MAME's leland driver, BSD-3-Clause):
//  - master and slave Z80 at 6 MHz, interleaved in 1/8-scanline slices
//  - 256-line frame (240 visible), 424 pixel clocks per line at 14.318181 MHz / 2
//  - master INT every 16 lines from line 8 (hold until acknowledged), coin NMI at vblank
//  - 64 KB bitmap VRAM written through auto-incrementing ports, 2048x2048 ROM tilemap
//    behind it, 1024-entry BGR233 palette
//  - 93C46 EEPROM, 16 KB battery RAM, AY-8910 port A as graphics/DAC latch
//  - three steering encoders, three analog pedals
class OffroadMachine final : public Machine {
public:
    // Without an explicit sound board, the 80186 board is built from the romset.
    explicit OffroadMachine(const Romset& roms, std::unique_ptr<SoundBoard> sound = nullptr);

    const char* name() const override { return "Super Off-Road (rev 4)"; }
    void run_frame(const MachineInputs& in) override;
    const FrameBuffer& frame() const override { return fb_; }
    std::uint64_t frame_number() const override { return frame_; }

    void reset();
    void drain_audio(std::vector<float>& out) override { mixer_.drain(out); }
    bool splits_sound() const override { return sound_->splits_sound(); }
    void set_sound_mix(float music, float effects) override { sound_->set_sound_mix(music, effects); }
    bool save_state(std::vector<std::uint8_t>& out) override;
    bool load_state(const std::uint8_t* data, std::size_t size) override;
    SlotLoad load_state_keeping_records(const std::uint8_t* data, std::size_t size) override;
    std::uint64_t sync_hash() const override;
    void load_nvram(const std::filesystem::path& dir) override;
    bool save_nvram(const std::filesystem::path& dir) override;

    // Non-volatile memory. Images use the romset's layouts.
    void load_eeprom(const std::uint8_t* bytes128) { eeprom_.load_image(bytes128); }
    void save_eeprom(std::uint8_t* bytes128) const { eeprom_.save_image(bytes128); }
    void load_battery(const std::uint8_t* bytes, std::size_t n);
    const std::vector<std::uint8_t>& battery() const { return battery_; }

    // Debug / test access. io_trace sees every master I/O access (port, value, write).
    void (*io_trace)(void* ctx, std::uint16_t pc, std::uint8_t port, std::uint8_t v, bool write) = nullptr;
    void* io_trace_ctx = nullptr;
    // Where each CPU's code lives (0 = master, 1 = slave), for the recompiler.
    recomp::CpuLayout code_layout(int cpu) const;
    // Run a CPU on recompiled code (nullptr: interpreter only). Not owned. The result is
    // the same either way; only the speed differs.
    void set_runtime(int cpu, recomp::Runtime* r);
    // Called before every instruction or interrupt the interpreter runs, when set
    // (only with no runtime attached).
    void (*step_hook)(void* ctx, int cpu, const z80::Cpu& c) = nullptr;
    void* step_hook_ctx = nullptr;

    // True while the attract loop runs: no credit, no game. The game keeps this at master
    // RAM 0xE03E: 1 in attract mode, 0 from a coin until game over.
    void record_tiles(bool on) override;
    bool attract_mode() const { return master_ram_[0x03e] == 1; }

    const z80::Cpu& master() const { return master_; }
    const z80::Cpu& slave() const { return slave_; }
    int vpos() const { return line_; }
    const std::uint8_t* vram() const { return vram_.data(); }
    const std::uint8_t* master_ram() const { return master_ram_.data(); }
    // Write a byte of the master's RAM (0xE000-0xEFFF), between frames.
    void poke_master(std::uint16_t addr, std::uint8_t v) {
        if (addr >= 0xe000 && addr < 0xf000) master_ram_[addr - 0xe000] = v;
    }
    const std::uint8_t* slave_ram() const { return slave_ram_.data(); }
    const std::vector<std::uint8_t>& master_rom() const { return master_rom_; }  // for research tools
    // Time Trial: the first race of the next game runs on this track (layout 0-7, plus 8 for
    // the reverse direction, as RAM E045 numbers them); -1 puts the game's own order back.
    // It changes the first entry of the race order list (RamMap::race_list), which is data the
    // race loader reads, so recompiled code is unaffected. False if this version's list
    // isn't known.
    bool set_first_race(int track);
    // Time Trial. begin_trial sets the player records and track records (battery RAM) and
    // the EEPROM aside and runs on a cleared battery RAM, so every trial starts with a new
    // player's stock truck and the game's own records are left alone; nothing is saved to
    // disk until end_trial puts them back. The next game's first race is on `track`.
    bool begin_trial(int track);
    void end_trial();
    bool in_trial() const { return trial_; }
    // A track of the player's own (track/custom_track.h) in layout 7's place, revision 4
    // only; nullptr puts the game's own back. It is data the race loader reads, so recompiled
    // code is unaffected. Save states made with one load only while the same one is in.
    bool set_custom_track(std::shared_ptr<const track::BuiltTrack> t);
    // The HD scene of a custom track, while HD views are recorded: kCustomView | its id. The
    // picture comes from no pack: the app draws one (track/track_hd.h).
    static constexpr std::uint64_t kCustomView = 0x4355535400000000ull;
    const track::BuiltTrack* custom_track() const { return custom_.get(); }
    // A race on the custom track is on screen.
    bool custom_race_shown() const;
    // As a race loads, stops the three computer trucks before they are placed on the grid
    // (their routine pointed at a RET), so they are never drawn, and parks them far off the
    // track, where nothing touches them. True once all three are parked; call it each frame
    // until then. keep_ironman leaves the grey truck racing (for tests: it finishes on its own).
    bool park_computer_trucks(bool keep_ironman = false);
    // Truck t as the last frame drew it, for Time Trial's ghost: the foreground layer's
    // pixels around where its position puts it on screen (ram-map.md, +14). With the other
    // trucks parked off the track, nothing else is drawn there. False when none are found.
    // anchor_x, anchor_y: where the fit puts it (unrounded); facing: +1B, which picks the
    // truck's picture (GhostRecorder uses both to drop what isn't the truck).
    bool truck_picture(int t, GhostLook& look, int& x, int& y, double& anchor_x, double& anchor_y, int& facing) const;
    audio::Mixer& mixer() { return mixer_; }
    GameVersion version() const { return version_; }
    // Where this version keeps what the port reads; nullptr when that isn't known.
    const RamMap* map() const { return map_; }
    const std::vector<std::uint8_t>& slave_rom() const { return slave_rom_; }
    const std::uint8_t* palette_ram() const { return palette_ram_.data(); }
    std::uint16_t xscroll() const { return xscroll_; }
    std::uint16_t yscroll() const { return yscroll_; }
    std::uint8_t gfxbank() const { return gfxbank_; }
    // Called at the start of vblank (line 240), where MAME ends a video frame.
    void (*vblank_hook)(void* ctx, const OffroadMachine& m) = nullptr;
    void* vblank_hook_ctx = nullptr;

private:
    struct VramPort {
        std::uint16_t addr = 0;
        std::uint8_t latch[2] = {0, 0};
        bool buffer = false;
    };

    // memory maps
    void update_master_bank();
    void update_palette_view();
    void set_slave_bank(std::uint8_t data);
    void serialize(StateIO& s);
    bool state_ok() const;  // whether what serialize() just read can be a board's state
    void rebuild_maps();
    bool can_take_records(const std::vector<std::uint8_t>& battery) const;
    std::vector<std::uint32_t> changed_code() const;

    // bus handlers
    static std::uint8_t master_read(void* ctx, std::uint16_t a);
    static void master_write(void* ctx, std::uint16_t a, std::uint8_t v);
    static std::uint8_t master_in(void* ctx, std::uint16_t port);
    static void master_out(void* ctx, std::uint16_t port, std::uint8_t v);
    static std::uint8_t slave_read(void* ctx, std::uint16_t a);
    static void slave_write(void* ctx, std::uint16_t a, std::uint8_t v);
    static std::uint8_t slave_in(void* ctx, std::uint16_t port);
    static void slave_out(void* ctx, std::uint16_t port, std::uint8_t v);

    std::uint8_t input_r(int offset);
    void output_w(int offset, std::uint8_t v);
    void sound_port_w(std::uint8_t v);
    std::uint8_t dial_value(int index, std::uint8_t new_input);
    void video_addr_w(int offset, std::uint8_t v, int num);
    std::uint8_t vram_port_r(int offset, int num);
    void vram_port_w(int offset, std::uint8_t v, int num);

    // per-line work
    void begin_line(int line);
    void run_cpus(std::uint64_t target);
    void render_line(int line);
    void snapshot_palette();

    // ROM
    std::vector<std::uint8_t> master_rom_;   // 0x40000, rotated
    std::vector<std::uint8_t> slave_rom_;    // 0x80000 (Track-Pak 0x90000), rotated twice
    // Both as they came, for the recompiler: tracks and Time Trial change the ones above.
    std::shared_ptr<const std::vector<std::uint8_t>> master_original_, slave_original_;
    std::vector<std::uint8_t> bg_prom_;      // 0x20000 tilemap
    std::vector<std::uint8_t> tiles_;        // 4096 tiles x 64 pixels (0..7)
    bool record_tiles_ = false;
    // Each line's scroll and tile bank as it was drawn, for the HD tile layout (also after a
    // state load, so they are part of save states from version 2).
    std::array<std::uint16_t, 240> line_xscroll_{}, line_yscroll_{};
    std::array<std::uint8_t, 240> line_bank_{};
    std::uint32_t io_version_ = 2;
    std::shared_ptr<const track::BuiltTrack> custom_;
    std::vector<track::RomPatch> custom_undo_;  // the bytes it covers
    void compose_custom_picture();  // the save state version serialize() reads or writes
    void build_spans();

    // The sprite list, for HD scenes. The master hands the slave a list of sprites in video
    // RAM and then a marker; the slave's picture of them is on screen from the second frame
    // after. Kept for the last frames so that a state load
    // (rewind, rollback, run-ahead) finds its list again; it is no part of save states.
    struct SpriteList {
        using Batch = std::shared_ptr<const std::vector<FrameSprite>>;
        std::array<std::uint8_t, 8> bytes{};  // the sprite being written
        std::uint16_t after = 0;              // where the list ends so far
        std::vector<FrameSprite> building;
        std::vector<std::pair<int, Batch>> waiting;  // frames until shown
        Batch shown, before, older;  // on screen, and on screen until then, and before that
        // With no truck in the one shown: the last that had one, which may not have been wiped.
        Batch standing;
        // The flags, pickups and blocks it drops from its lists without wiping them, as a race is won.
        std::vector<FrameSprite> left;
        std::vector<std::uint8_t> lasted;  // for each sprite shown, how many lists it has been there
        int age = 0;
    };
    struct SpriteHistory {
        std::uint64_t frame = ~0ull, hash = 0;
        SpriteList list;
    };
    static constexpr std::size_t kSpriteHistory = 1024;  // about 15 seconds
    SpriteList sprite_list_;
    std::vector<SpriteHistory> sprite_history_;
    void sprite_list_w(std::uint16_t addr, std::uint8_t v);
    void sprite_list_end();
    void sprite_list_tick();       // a new frame begins
    void sprite_list_show(SpriteList::Batch next);
    void sprite_list_remember();   // this frame's list, for state loads
    void sprite_list_recall();
    void build_sprites();
    // A sprite's picture in the slave's ROM, and where it goes. pixel(position in the frame,
    // colour): only the pixels it has, on the screen.
    struct Picture {
        int left = 0, top = 0, bytes = 0, height = 0, data = 0;
        std::size_t base = 0, limit = 0;
        bool block = false;  // no picture of its own: the game copies the track's there
    };
    Picture picture_of(const FrameSprite& s) const;
    template <typename Pixel> void each_pixel(const Picture& p, const Pixel& pixel) const;
    int colour_of(const FrameSprite& s, int v) const;
    bool still_standing(const std::vector<FrameSprite>& list) const;

    // RAM
    std::array<std::uint8_t, 0x1000> master_ram_{};
    int first_race_original_ = -1;  // the race order's first entry, while set_first_race changes it
    bool trial_ = false;
    std::vector<std::uint8_t> trial_battery_;  // the records set aside during a trial
    std::uint8_t trial_eeprom_[128] = {};
    std::array<std::uint8_t, 0x1000> slave_ram_{};
    std::array<std::uint8_t, 0x400> palette_ram_{};
    std::vector<std::uint8_t> battery_;      // 0x4000
    std::vector<std::uint8_t> vram_;         // 0x10000
    std::array<std::uint8_t, 256> zero_page_{};
    std::array<std::uint8_t, 256> junk_page_{};

    z80::Bus master_bus_, slave_bus_;
    z80::Cpu master_, slave_;
    recomp::Runtime* runtime_[2] = {nullptr, nullptr};
    Eeprom93C46 eeprom_;
    Ay8910 ay_;
    audio::Mixer mixer_;
    int mix_master_dac_[2] = {};
    std::unique_ptr<SoundBoard> sound_;
    GameVersion version_ = GameVersion::Rev4;
    const RamMap* map_ = nullptr;
    bool track_pak_ = false;
    bool two_player_ = false;
    // Which game a save state belongs to: the ROM size, with the version in the top bits
    // (0 for rev 4, so its states from before other versions existed still load).
    std::uint32_t rom_id() const {
        return (std::uint32_t(master_rom_.size() + slave_rom_.size()) | (std::uint32_t(version_) << 28)) ^
               (custom_ ? custom_->id : 0u);
    }

    // board state
    std::uint8_t alt_bank_ = 0;
    std::uint8_t slave_bank_ = 0;
    std::uint8_t top_board_bank_ = 0;
    std::uint8_t sound_port_bank_ = 0;
    std::uint8_t gfx_control_ = 0;
    std::uint8_t gfxbank_ = 0;
    std::uint8_t dac_control_ = 0;
    std::uint8_t analog_result_ = 0xff;
    bool palette_view_ = false;
    std::uint16_t xscroll_ = 0, yscroll_ = 0;
    VramPort vram_port_[2];
    std::uint8_t dial_last_input_[3] = {};
    std::uint8_t dial_last_result_[3] = {};
    bool battery_dirty_ = false;
    bool eeprom_unsaved_ = false;  // changed, and not on the disk yet

    // inputs as the ports see them
    std::uint8_t in0_ = 0xff, in1_ = 0xff, in3_base_ = 0xff;
    std::uint8_t pedal_[3] = {};
    std::uint8_t dial_pos_[3] = {};
    float dial_frac_[3] = {};

    // timing
    int line_ = 0;
    std::uint64_t cycle_frac_ = 0;     // remainder of xtal->Z80 cycle conversion
    std::uint64_t line_start_cycle_ = 0;

    FrameBuffer fb_;
    std::uint64_t frame_ = 0;
};

} // namespace offroad::leland
