#if defined(__APPLE__) && defined(__aarch64__) && !defined(OFFROAD_SCALAR_SCANLINE)
#include "scanline_neon.h"
#endif
#include "machine/leland/offroad_machine.h"
#include "machine/leland/offroad_ram.h"

#include "recomp/runtime.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <system_error>

#include "core/machine_timing.h"
#include "core/paths.h"
#include "machine/leland/leland_sound.h"

namespace offroad::leland {

namespace {

constexpr int kVisibleLines = timing::kScreenHeight;          // 240
constexpr int kTotalLines = int(timing::kVTotal);             // 256
constexpr int kVblankStart = kVisibleLines;
// Z80 cycles per line = 848 xtal ticks * 6 MHz / 14.318181 MHz  (~355.36)
constexpr std::uint64_t kLineNumerator = std::uint64_t(timing::kHTotal * timing::kPixelClockDivider) * timing::kZ80ClockHz;
constexpr std::uint64_t kLineDenominator = std::uint64_t(timing::kVideoXtalHz);
// The two lists of sprites the master leaves the slave in video RAM, in turn, at F000 and
// F200: 8 bytes a sprite, then a 3 that hands the list over. How many there are depends on
// the trucks in the race.
constexpr std::uint16_t kSpriteListAt = 0xf000, kSpriteListEnd = 0xf400;

// MAME leland_state::rotate_memory: in each 32 KB bank above 0x10000, the first
// 8 KB moves to the end.
void rotate_memory(std::vector<std::uint8_t>& rom) {
    std::uint8_t temp[0x2000];
    for (std::size_t start = 0x10000; start + 0x8000 <= rom.size(); start += 0x8000) {
        std::memcpy(temp, &rom[start], 0x2000);
        std::memmove(&rom[start], &rom[start + 0x2000], 0x6000);
        std::memcpy(&rom[start + 0x6000], temp, 0x2000);
    }
}

} // namespace

OffroadMachine::OffroadMachine(const Romset& roms, std::unique_ptr<SoundBoard> sound)
    : master_rom_(roms.region(Region::Master)),
      slave_rom_(roms.region(Region::Slave)),
      bg_prom_(roms.region(Region::BgProm)),
      battery_(0x4000, 0),
      vram_(0x10000, 0),
      sound_(std::move(sound)),
      version_(roms.version),
      map_(ram_map(roms.version)),
      track_pak_(game_set(roms.version).track_pak),
      two_player_(game_set(roms.version).two_player) {
    // Master board DACs (ls374 + binary-weighted resistors), fed from VRAM each scanline.
    mix_master_dac_[0] = mixer_.add_source(0.0625f);
    mix_master_dac_[1] = mixer_.add_source(0.0625f);
    mixer_.set_master_volume(2.0f);  // MAME's mix peaks around 0.4 for this game
    if (!sound_) sound_ = std::make_unique<LelandSoundBoard>(roms.region(Region::AudioCpu), &mixer_);

    rotate_memory(master_rom_);
    rotate_memory(slave_rom_);
    rotate_memory(slave_rom_);
    master_original_ = std::make_shared<const std::vector<std::uint8_t>>(master_rom_);
    slave_original_ = std::make_shared<const std::vector<std::uint8_t>>(slave_rom_);

    // Decode the 3-bitplane 8x8 background tiles once.
    const auto& gfx = roms.region(Region::BgGfx);
    const std::size_t plane = gfx.size() / 3;
    const int ntiles = int(plane / 8);
    tiles_.assign(std::size_t(ntiles) * 64, 0);
    for (int t = 0; t < ntiles; ++t)
        for (int y = 0; y < 8; ++y) {
            const std::size_t o = std::size_t(t) * 8 + std::size_t(y);
            const std::uint8_t p0 = gfx[o], p1 = gfx[plane + o], p2 = gfx[2 * plane + o];
            for (int x = 0; x < 8; ++x) {
                const int b = 7 - x;
                tiles_[std::size_t(t) * 64 + std::size_t(y) * 8 + std::size_t(x)] =
                    std::uint8_t((((p0 >> b) & 1) << 2) | (((p1 >> b) & 1) << 1) | ((p2 >> b) & 1));
            }
        }

    {
        auto set = std::make_shared<TileSet>();
        set->count = ntiles;
        set->pixels = tiles_;
        set->hashes.resize(std::size_t(ntiles));
        for (int t = 0; t < ntiles; ++t) {
            std::uint64_t h = 1469598103934665603ull;  // FNV-1a over the 64 colour numbers
            for (int i = 0; i < 64; ++i) h = (h ^ tiles_[std::size_t(t) * 64 + std::size_t(i)]) * 1099511628211ull;
            set->hashes[std::size_t(t)] = h;
        }
        fb_.tiles = std::move(set);
    }

    eeprom_.load_image(roms.region(Region::Eeprom).data());

    // --- master bus ----------------------------------------------------------------
    master_bus_.ctx = this;
    master_bus_.read = master_read;
    master_bus_.write = master_write;
    master_bus_.in = master_in;
    master_bus_.out = master_out;
    master_bus_.map_read(0x0000, 0x2000, master_rom_.data());
    master_bus_.map_read(0xe000, 0x1000, master_ram_.data());
    master_bus_.map_write(0xe000, 0x1000, master_ram_.data());
    for (std::uint32_t a : {0xf400u, 0xf500u, 0xf600u, 0xf700u}) {
        master_bus_.map_read(a, 0x100, zero_page_.data());
        master_bus_.map_write(a, 0x100, junk_page_.data());
    }
    for (std::uint32_t a = 0xf900; a < 0x10000; a += 0x100) {
        master_bus_.map_read(a, 0x100, zero_page_.data());
        master_bus_.map_write(a, 0x100, junk_page_.data());
    }
    for (std::uint32_t a = 0; a < 0x2000; a += 0x100) master_bus_.wr[a >> 8] = junk_page_.data();
    // 0x2000-0xdfff: banks (update_master_bank); 0xf000-0xf3ff: palette view;
    // 0xf800 page: video address handler.
    master_.bus = &master_bus_;

    // --- slave bus -----------------------------------------------------------------
    slave_bus_.ctx = this;
    slave_bus_.read = slave_read;
    slave_bus_.write = slave_write;
    slave_bus_.in = slave_in;
    slave_bus_.out = slave_out;
    // 0000-1fff ROM, 4000-bfff bank, c000 bank latch, e000-efff RAM, f800 video
    // registers; everything else reads 0 and ignores writes.
    for (std::uint32_t a = 0; a < 0x10000; a += 0x100) {
        const int pg = int(a >> 8);
        if (a == 0xc000 || a == 0xf800) continue;  // handler pages
        slave_bus_.wr[pg] = junk_page_.data();
        if (a >= 0x2000 && !(a >= 0x4000 && a < 0xc000)) slave_bus_.rd[pg] = zero_page_.data();
    }
    slave_bus_.map_read(0x0000, 0x2000, slave_rom_.data());
    slave_bus_.map_read(0xe000, 0x1000, slave_ram_.data());
    slave_bus_.map_write(0xe000, 0x1000, slave_ram_.data());
    slave_.bus = &slave_bus_;

    reset();
}

void OffroadMachine::reset() {
    // AY reset first (MAME resets child devices before the driver): its port A goes to
    // input, which outputs 0xff; machine_reset then writes 0.
    ay_.connect(
        this,
        [](void* c, std::uint8_t v) { static_cast<OffroadMachine*>(c)->sound_port_w(v); },
        [](void* c) -> std::uint8_t { return static_cast<OffroadMachine*>(c)->gfx_control_; });
    ay_.reset();
    eeprom_.reset();
    sound_->reset();

    sound_port_w(0);
    palette_view_ = false;
    update_palette_view();
    analog_result_ = 0xff;
    std::memset(dial_last_input_, 0, sizeof dial_last_input_);
    std::memset(dial_last_result_, 0, sizeof dial_last_result_);
    top_board_bank_ = 0;
    sound_port_bank_ = 0;
    alt_bank_ = 0;
    update_master_bank();
    set_slave_bank(0);

    master_.reset();
    slave_.reset();
    master_.set_reset(false);
    slave_.set_reset(false);
    master_.set_nmi(false);
    slave_.set_nmi(false);
    slave_.set_irq(false);
}

void OffroadMachine::load_battery(const std::uint8_t* bytes, std::size_t n) {
    std::memcpy(battery_.data(), bytes, std::min(n, battery_.size()));
}

namespace {
bool read_file(const std::filesystem::path& p, std::uint8_t* dst, std::size_t n) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.read(reinterpret_cast<char*>(dst), std::streamsize(n));
    return std::size_t(f.gcount()) == n;
}
} // namespace

void OffroadMachine::load_nvram(const std::filesystem::path& dir) {
    // Missing files keep the defaults: factory EEPROM from the romset, zeroed battery RAM.
    std::uint8_t e[128];
    if (read_file(dir / "eeprom.bin", e, sizeof e)) eeprom_.load_image(e);
    std::vector<std::uint8_t> b(battery_.size());
    if (read_file(dir / "battery.bin", b.data(), b.size())) battery_ = b;
    eeprom_.take_dirty();
    battery_dirty_ = false;
}

bool OffroadMachine::save_nvram(const std::filesystem::path& dir) {
    if (trial_) return true;  // a time trial's records are thrown away
    if (eeprom_.take_dirty()) eeprom_unsaved_ = true;
    if (eeprom_unsaved_) {
        std::uint8_t e[128];
        eeprom_.save_image(e);
        eeprom_unsaved_ = !write_whole(dir / "eeprom.bin", e, sizeof e);
    }
    if (battery_dirty_) battery_dirty_ = !write_whole(dir / "battery.bin", battery_.data(), battery_.size());
    return !eeprom_unsaved_ && !battery_dirty_;
}

// --- memory maps ------------------------------------------------------------------------

void OffroadMachine::update_master_bank() {
    static constexpr std::uint32_t kBankList[8] = {0x02000, 0x02000, 0x10000, 0x18000,
                                                   0x20000, 0x28000, 0x30000, 0x38000};
    std::uint32_t base = kBankList[alt_bank_ & 7];
    if (base + 0x8000 > master_rom_.size()) base = kBankList[0];
    master_bus_.map_read(0x2000, 0x8000, master_rom_.data() + base);
    for (std::uint32_t a = 0x2000; a < 0xa000; a += 0x100) master_bus_.wr[a >> 8] = junk_page_.data();

    if ((alt_bank_ & 7) == 1) {
        // Battery RAM view. Writes go through the handler so saves can be detected.
        master_bus_.map_read(0xa000, 0x4000, battery_.data());
        master_bus_.map_write(0xa000, 0x4000, nullptr);
    } else {
        master_bus_.map_read(0xa000, 0x4000, master_rom_.data() + 0xa000);
        for (std::uint32_t a = 0xa000; a < 0xe000; a += 0x100) master_bus_.wr[a >> 8] = junk_page_.data();
    }
}

void OffroadMachine::update_palette_view() {
    if (palette_view_) {
        master_bus_.map_read(0xf000, 0x400, palette_ram_.data());
        master_bus_.map_write(0xf000, 0x400, palette_ram_.data());
    } else {
        for (std::uint32_t a = 0xf000; a < 0xf400; a += 0x100) {
            master_bus_.rd[a >> 8] = zero_page_.data();
            master_bus_.wr[a >> 8] = junk_page_.data();
        }
    }
}

void OffroadMachine::set_slave_bank(std::uint8_t data) {
    slave_bank_ = data;
    std::uint32_t base = 0x10000 + 0x8000u * (data & 0x0f);
    if (base + 0x8000 > slave_rom_.size()) base = 0x10000;
    slave_bus_.map_read(0x4000, 0x8000, slave_rom_.data() + base);
}

// --- master bus handlers ------------------------------------------------------------------

std::uint8_t OffroadMachine::master_read(void*, std::uint16_t) {
    return 0;  // only reached for write-only registers
}

void OffroadMachine::master_write(void* ctx, std::uint16_t a, std::uint8_t v) {
    auto* m = static_cast<OffroadMachine*>(ctx);
    if (a >= 0xa000 && a < 0xe000) {  // battery RAM (view enabled)
        std::uint8_t& cell = m->battery_[a - 0xa000];
        if (cell != v) { cell = v; m->battery_dirty_ = true; }
    } else if (a == 0xf800 || a == 0xf801) {
        m->video_addr_w(a & 1, v, 0);
    }
}

std::uint8_t OffroadMachine::master_in(void* ctx, std::uint16_t port) {
    auto* m = static_cast<OffroadMachine*>(ctx);
    if (m->io_trace) {
        auto saved = m->io_trace;
        m->io_trace = nullptr;
        const std::uint8_t v = master_in(ctx, port);
        m->io_trace = saved;
        m->io_trace(m->io_trace_ctx, m->master_.pc, std::uint8_t(port), v, false);
        return v;
    }
    const int p = port & 0xff;
    // MAME init_offroad: VRAM ports at 0x00 and 0x40, I/O at 0xc0 and 0x80.
    // init_offroadt (Track-Pak): VRAM ports at 0x80, I/O at 0x40.
    if (m->track_pak_) {
        if (p >= 0x80 && p < 0xa0) return m->vram_port_r(p & 0x1f, 0);
        if (p >= 0x40 && p < 0x60) return m->input_r(p & 0x1f);
    } else {
        if (p < 0x20 || (p >= 0x40 && p < 0x60)) return m->vram_port_r(p & 0x1f, 0);
        if ((p >= 0x80 && p < 0xa0) || (p >= 0xc0 && p < 0xe0)) return m->input_r(p & 0x1f);
    }
    switch (p) {
    case 0xf2:
        m->sound_->run_until(m->master_.cycles);
        return m->sound_->response_r();
    case 0xf8: return m->dial_value(2, m->dial_pos_[2]);
    case 0xf9: return m->dial_value(0, m->dial_pos_[0]);
    case 0xfb: return m->dial_value(1, m->dial_pos_[1]);
    case 0xfd: return m->analog_result_;
    case 0xfe: return 0x00;   // analog status: never busy
    case 0xff: return 0x00;   // keycard (not fitted); bit 7 forced low
    default: return 0x00;
    }
}

void OffroadMachine::master_out(void* ctx, std::uint16_t port, std::uint8_t v) {
    auto* m = static_cast<OffroadMachine*>(ctx);
    if (m->io_trace) m->io_trace(m->io_trace_ctx, m->master_.pc, std::uint8_t(port), v, true);
    const int p = port & 0xff;
    if (m->track_pak_) {
        if (p >= 0x80 && p < 0xa0) { m->vram_port_w(p & 0x1f, v, 0); return; }
        if (p >= 0x40 && p < 0x50) { m->output_w(p & 0x0f, v); return; }
    } else {
        if (p < 0x20 || (p >= 0x40 && p < 0x60)) { m->vram_port_w(p & 0x1f, v, 0); return; }
        if ((p >= 0x80 && p < 0x90) || (p >= 0xc0 && p < 0xd0)) { m->output_w(p & 0x0f, v); return; }
    }
    switch (p) {
    case 0xf0:
        m->alt_bank_ = v & 0x0f;
        m->update_master_bank();
        m->sound_->run_until(m->master_.cycles);
        m->sound_->control_w(v);
        break;
    case 0xf2:
        m->sound_->run_until(m->master_.cycles);
        m->sound_->command_lo_w(v);
        break;
    case 0xf4:
        m->sound_->run_until(m->master_.cycles);
        m->sound_->command_hi_w(v);
        break;
    case 0xfe: {
        static constexpr int kAnalogPorts = 6;
        const int idx = v & 0x0f;
        if (idx < 3) m->analog_result_ = m->pedal_[idx];
        else if (idx < kAnalogPorts) m->analog_result_ = m->dial_pos_[idx - 3];
        else m->analog_result_ = 0;
        m->top_board_bank_ = v & 0xc0;
        m->update_master_bank();
        break;
    }
    default:
        break;
    }
}

std::uint8_t OffroadMachine::input_r(int offset) {
    switch (offset) {
    case 0x00: return in0_;
    case 0x01: return std::uint8_t(slave_.halted ? (in1_ ^ 0x01) : in1_);
    case 0x02:
    case 0x12:
        master_.set_nmi(false);
        return 0xff;
    case 0x03:
    case 0x13: return ay_.data_r();
    case 0x10: return 0xff;
    case 0x11: {
        std::uint8_t v = std::uint8_t(in3_base_ & ~0x03);
        if (eeprom_.read_do(master_.cycles)) v |= 0x01;
        if (line_ < kVblankStart) v |= 0x02;  // vblank is active low
        return v;
    }
    default: return 0xff;
    }
}

void OffroadMachine::output_w(int offset, std::uint8_t v) {
    switch (offset) {
    case 0x09:  // MCONT
        slave_.set_reset(!(v & 0x01));
        palette_view_ = (v & 0x02) != 0;
        update_palette_view();
        slave_.set_nmi(!(v & 0x04));
        slave_.set_irq(!(v & 0x08));
        eeprom_.write_lines((v >> 4) & 1, (v >> 5) & 1, (v >> 6) & 1, master_.cycles);
        break;
    case 0x0a: ay_.address_w(v); break;
    case 0x0b: ay_.data_w(v); break;
    case 0x0c: xscroll_ = std::uint16_t((xscroll_ & 0xff00) | v); break;
    case 0x0d: xscroll_ = std::uint16_t((xscroll_ & 0x00ff) | (v << 8)); break;
    case 0x0e: yscroll_ = std::uint16_t((yscroll_ & 0xff00) | v); break;
    case 0x0f: yscroll_ = std::uint16_t((yscroll_ & 0x00ff) | (v << 8)); break;
    default: break;
    }
}

void OffroadMachine::sound_port_w(std::uint8_t v) {
    gfxbank_ = v;
    gfx_control_ = v;
    dac_control_ = v & 3;
    sound_port_bank_ = v & 0x24;
    update_master_bank();
}

std::uint8_t OffroadMachine::dial_value(int index, std::uint8_t new_input) {
    int delta = int(new_input) - int(dial_last_input_[index]);
    std::uint8_t result = dial_last_result_[index] & 0x80;
    dial_last_input_[index] = new_input;
    if (delta > 0x80) delta -= 0x100;
    else if (delta < -0x80) delta += 0x100;
    if (delta < 0) { result = 0x80; delta = -delta; }
    else if (delta > 0) result = 0x00;
    if (delta > 0x1f) delta = 0x1f;
    result = std::uint8_t(result | ((dial_last_result_[index] + delta) & 0x1f));
    dial_last_result_[index] = result;
    return result;
}

// --- slave bus handlers --------------------------------------------------------------------

std::uint8_t OffroadMachine::slave_read(void* ctx, std::uint16_t a) {
    auto* m = static_cast<OffroadMachine*>(ctx);
    if (a == 0xf802) return std::uint8_t(m->line_);
    return 0;
}

void OffroadMachine::slave_write(void* ctx, std::uint16_t a, std::uint8_t v) {
    auto* m = static_cast<OffroadMachine*>(ctx);
    if (a == 0xc000) m->set_slave_bank(v);
    else if (a == 0xf800 || a == 0xf801) m->video_addr_w(a & 1, v, 1);
}

std::uint8_t OffroadMachine::slave_in(void* ctx, std::uint16_t port) {
    const int p = port & 0xff;
    if ((p & 0xbf) < 0x20) return static_cast<OffroadMachine*>(ctx)->vram_port_r(p & 0x1f, 1);
    return 0;
}

void OffroadMachine::slave_out(void* ctx, std::uint16_t port, std::uint8_t v) {
    const int p = port & 0xff;
    if ((p & 0xbf) < 0x20) static_cast<OffroadMachine*>(ctx)->vram_port_w(p & 0x1f, v, 1);
}

// --- VRAM ports ----------------------------------------------------------------------------

void OffroadMachine::video_addr_w(int offset, std::uint8_t v, int num) {
    VramPort& s = vram_port_[num];
    if (!offset) {
        s.addr = std::uint16_t((s.addr & 0xfe00) | ((v << 1) & 0x01fe));
    } else {
        s.addr = std::uint16_t(((v << 9) & 0xfe00) | (s.addr & 0x01fe));
        s.buffer = (v & 0x80) != 0;
    }
}

std::uint8_t OffroadMachine::vram_port_r(int offset, int num) {
    VramPort& s = vram_port_[num];
    std::uint16_t addr = s.addr;
    const int inc = (offset >> 2) & 2;
    std::uint8_t ret;
    switch (offset & 7) {
    case 3:
        ret = vram_[addr];
        addr = std::uint16_t(addr + (inc & (addr << 1)));
        addr ^= 1;
        break;
    case 5:
        ret = vram_[addr | 1];
        addr = std::uint16_t(addr + inc);
        break;
    case 6:
        ret = vram_[addr & ~1];
        addr = std::uint16_t(addr + inc);
        break;
    default:
        ret = 0;
        break;
    }
    s.addr = addr;
    return ret;
}

void OffroadMachine::vram_port_w(int offset, std::uint8_t data, int num) {
    VramPort& s = vram_port_[num];
    std::uint16_t addr = s.addr;
    const int inc = (offset >> 2) & 2;
    const bool trans = ((offset >> 4) & num) != 0;
    auto merge = [&](std::uint8_t d, std::uint8_t old) {
        if (trans) {
            if (!(d & 0xf0)) d |= old & 0xf0;
            if (!(d & 0x0f)) d |= old & 0x0f;
        }
        return d;
    };
    switch (offset & 7) {
    case 1:
        vram_[addr & ~1] = s.latch[0];
        vram_[addr | 1] = data;
        addr = std::uint16_t(addr + inc);
        break;
    case 2:
        vram_[addr & ~1] = data;
        vram_[addr | 1] = s.latch[1];
        addr = std::uint16_t(addr + inc);
        break;
    case 3:
        if (num == 0 && addr >= kSpriteListAt && addr < kSpriteListEnd) sprite_list_w(addr, data);
        vram_[addr] = merge(data, vram_[addr]);
        addr = std::uint16_t(addr + (inc & (addr << 1)));
        addr ^= 1;
        break;
    case 5:
        s.latch[1] = data;
        vram_[addr | 1] = merge(data, vram_[addr | 1]);
        addr = std::uint16_t(addr + inc);
        break;
    case 6:
        s.latch[0] = data;
        if (num == 0 && data == 3 && addr == sprite_list_.after) sprite_list_end();
        vram_[addr & ~1] = merge(data, vram_[addr & ~1]);
        addr = std::uint16_t(addr + inc);
        break;
    default:
        break;
    }
    s.addr = addr;
}

// --- frame loop ----------------------------------------------------------------------------

void OffroadMachine::run_frame(const MachineInputs& in) {
    // Inputs, as the cabinet's switches and encoders present them for this frame.
    in0_ = 0xff;
    if (two_player_) {
        // Two-player Track-Pak (MAME offroadt2p): start buttons on bits 0 and 2, player 2's
        // button on bit 6. A player's nitro button also presses their start button.
        if (in.player[0].nitro) in0_ = std::uint8_t(in0_ & ~(0x10 | 0x01));
        if (in.player[1].nitro) in0_ = std::uint8_t(in0_ & ~(0x40 | 0x04));
    } else {
        for (int p = 0; p < 3; ++p)
            if (in.player[p].nitro) in0_ = std::uint8_t(in0_ & ~(0x10 << p));
    }
    in1_ = 0xff;
    if (in.coin[0]) in1_ &= std::uint8_t(~0x08);
    if (in.coin[1]) in1_ &= std::uint8_t(~0x04);
    if (in.coin[2]) in1_ &= std::uint8_t(~0x02);
    in3_base_ = in.service ? 0xf7 : 0xff;
    for (int p = 0; p < 3; ++p) {
        pedal_[p] = in.player[p].pedal;
        dial_frac_[p] += in.player[p].dial_counts;
        const int whole = int(dial_frac_[p]);
        dial_frac_[p] -= float(whole);
        dial_pos_[p] = std::uint8_t(dial_pos_[p] + whole);
    }

    sprite_list_tick();
    for (int line = 0; line < kTotalLines; ++line) {
        begin_line(line);
        cycle_frac_ += kLineNumerator;
        const std::uint64_t budget = cycle_frac_ / kLineDenominator;
        cycle_frac_ %= kLineDenominator;
        line_start_cycle_ += budget;
        run_cpus(line_start_cycle_);
        if (line < kVisibleLines) render_line(line);
    }
    sound_->run_until(line_start_cycle_);
    mixer_.advance_to(line_start_cycle_ * 4);
    ++frame_;
    sprite_list_remember();
    if (record_tiles_) {
        build_spans();
        build_sprites();
    }
}

// --- sprite list ---------------------------------------------------------------------------

void OffroadMachine::sprite_list_w(std::uint16_t addr, std::uint8_t v) {
    if ((addr & 0x1ff) == 0) sprite_list_.building.clear();  // a new list
    sprite_list_.bytes[addr & 7] = v;
    if ((addr & 7) != 7) return;
    sprite_list_.after = std::uint16_t(addr + 1);
    const auto& b = sprite_list_.bytes;
    if (b[0] & 4) return;  // a filler
    FrameSprite s;
    s.flags = b[0];
    s.id = std::uint16_t(b[1] | b[2] << 8);
    s.depth = b[3];
    s.x = std::int16_t(b[4] | b[5] << 8);
    s.y = std::int16_t(b[6] | b[7] << 8);
    // Truck bodies, in the banks and range their pictures are in (the last of them, the
    // steepest, share a bank with the shadows): while the game draws one, the physics
    // workspace holds its position and angles. The Track-Pak's dune buggy is in other banks,
    // so it stays as it is.
    const int bank = s.id & 15;
    const bool body = (bank >= 0xa && bank <= 0xc) || (bank == 0xd && s.id < kTruckShadows);
    if (map_ && body && (s.flags & 0x0f) == 1) {
        const std::uint8_t* w = &master_ram_[std::size_t(map_->pose_work)];
        auto word = [w](int i) { return std::uint16_t(w[i * 2] | w[i * 2 + 1] << 8); };
        s.pose = {std::int16_t(word(0)), std::int16_t(word(1)), std::int16_t(word(2)), word(3),
                  std::int16_t(word(4)), std::int16_t(word(5)), std::int16_t(word(6))};
        s.posed = true;
    }
    if (sprite_list_.building.size() < 254) sprite_list_.building.push_back(s);
}

void OffroadMachine::sprite_list_end() {
    if (sprite_list_.waiting.size() >= 4) sprite_list_.waiting.erase(sprite_list_.waiting.begin());
    sprite_list_.waiting.emplace_back(2, std::make_shared<const std::vector<FrameSprite>>(std::move(sprite_list_.building)));
    sprite_list_.building.clear();
    sprite_list_.after = 0;
}

namespace {
bool is_truck(const FrameSprite& s) {  // or its shadow, for the buggies
    return s.posed || ((s.flags & 0x0f) == 1 && (s.id & 15) == 0xd && s.id >= kTruckShadows);
}
bool has_trucks(const std::vector<FrameSprite>& list) { return std::any_of(list.begin(), list.end(), is_truck); }
}

void OffroadMachine::sprite_list_show(SpriteList::Batch next) {
    constexpr int kFixture = 40;  // lists, over a second: longer than any dust hangs in one place
    SpriteList& l = sprite_list_;
    auto at = [](const std::vector<FrameSprite>& list, const FrameSprite& s) {  // a flag's picture changes, its place doesn't
        return std::size_t(std::find_if(list.begin(), list.end(), [&](const FrameSprite& o) { return o.x == s.x && o.y == s.y && o.flags == s.flags; }) - list.begin());
    };
    if (!l.shown) l.shown = std::make_shared<const std::vector<FrameSprite>>();
    std::vector<std::uint8_t> lasted(next->size(), 0);
    for (std::size_t i = 0; i < next->size(); ++i)
        if (const std::size_t was = at(*l.shown, (*next)[i]); was < l.lasted.size()) lasted[i] = std::uint8_t(std::min(l.lasted[was] + 1, 255));
    std::erase_if(l.left, [&](const FrameSprite& s) {
        return at(*next, s) < next->size() || !(picture_of(s).block ? has_trucks(*next) : still_standing({s}));
    });
    for (std::size_t i = 0; i < l.shown->size() && i < l.lasted.size(); ++i)
        if (const FrameSprite& s = (*l.shown)[i]; l.lasted[i] >= kFixture && !is_truck(s) && at(*next, s) == next->size()) l.left.push_back(s);
    if (has_trucks(*next)) l.standing.reset();
    else if (has_trucks(*l.shown)) l.standing = l.shown;
    l.lasted = std::move(lasted);
    l.older = std::move(l.before);
    l.before = std::move(l.shown);
    l.shown = std::move(next);
    l.age = 0;
}

void OffroadMachine::sprite_list_tick() {
    ++sprite_list_.age;
    for (auto& w : sprite_list_.waiting)
        if (--w.first == 0) {
            sprite_list_show(w.second);
        }
    std::erase_if(sprite_list_.waiting, [](const auto& w) { return w.first <= 0; });
}

namespace {
std::uint64_t ram_hash(const std::array<std::uint8_t, 0x1000>& ram) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < ram.size(); i += 8) {
        std::uint64_t v;
        std::memcpy(&v, &ram[i], 8);
        h = (h ^ v) * 1099511628211ull;
        h ^= h >> 29;
    }
    return h;
}
}

void OffroadMachine::sprite_list_remember() {
    if (sprite_history_.empty()) sprite_history_.resize(kSpriteHistory);
    SpriteHistory& h = sprite_history_[std::size_t(frame_ % kSpriteHistory)];
    h.frame = frame_;
    h.hash = ram_hash(master_ram_);
    h.list = sprite_list_;
}

void OffroadMachine::sprite_list_recall() {
    const SpriteHistory* h = sprite_history_.empty() ? nullptr : &sprite_history_[std::size_t(frame_ % kSpriteHistory)];
    if (h && h->frame == frame_ && h->hash == ram_hash(master_ram_)) sprite_list_ = h->list;
    else sprite_list_ = {};
}

// The slave's ROM has a 16-byte header for each picture (type, x offset, the picture for even
// x and its width in bytes, the same for odd x, y offset, height) in the bank the id's low 4
// bits name, and two pixels a byte, 0 transparent.
OffroadMachine::Picture OffroadMachine::picture_of(const FrameSprite& s) const {
    Picture p;
    p.base = 0x10000 + 0x8000 * std::size_t(s.id & 15);
    p.limit = std::min(p.base + 0x8000, slave_rom_.size());
    auto rom = [&](int a) -> std::uint8_t {  // the bank shows at 4000
        const std::size_t at = p.base + std::size_t(a & 0xffff) - 0x4000;
        return (a & 0xffff) >= 0x4000 && at < p.limit ? slave_rom_[at] : std::uint8_t(0);
    };
    const int h = s.id & 0xfff0;
    const int x = s.x - std::int8_t(rom(h + 1));
    const bool odd = x & 1;
    p.block = rom(h) == 2;
    p.data = odd ? rom(h + 5) | rom(h + 6) << 8 : rom(h + 2) | rom(h + 3) << 8;
    p.bytes = rom(h + (odd ? 7 : 4));
    p.left = (x >> 1) * 2;
    p.top = s.y - std::int8_t(rom(h + 8));
    p.height = rom(h + 9);
    return p;
}

template <typename Pixel>
void OffroadMachine::each_pixel(const Picture& p, const Pixel& pixel) const {
    for (int r = 0; r < p.height; ++r) {
        const int y = p.top + r;
        if (y < 0 || y >= FrameBuffer::kHeight) continue;
        for (int c = 0; c < p.bytes; ++c) {
            const int a = (p.data + r * p.bytes + c) & 0xffff;
            const std::size_t from = p.base + std::size_t(a) - 0x4000;
            const std::uint8_t v = a >= 0x4000 && from < p.limit ? slave_rom_[from] : std::uint8_t(0);
            if (!v) continue;
            for (int k = 0; k < 2; ++k)
                if (const int px = p.left + c * 2 + k; (k ? v & 0x0f : v & 0xf0) && px >= 0 && px < FrameBuffer::kWidth)
                    pixel(std::size_t(y) * FrameBuffer::kWidth + std::size_t(px), v << 1 | k);
        }
    }
}

// The foreground pen of a picture's pixel (v as each_pixel gives it), in the sprite's colour:
// the slave has a table for each, byte for byte.
int OffroadMachine::colour_of(const FrameSprite& s, int v) const {
    const int colour = s.flags >> 4 & 7;
    const int byte = colour ? slave_ram_[std::size_t(colour) * 256 + std::size_t(v >> 1)] : v >> 1;
    return v & 1 ? byte & 15 : byte >> 4;
}

// Whether a list that is no longer shown is still on the screen: the game starts its lists
// afresh without wiping (to announce a race, over the trucks on the grid).
bool OffroadMachine::still_standing(const std::vector<FrameSprite>& list) const {
    std::vector<std::uint8_t> want(std::size_t(FrameBuffer::kWidth) * FrameBuffer::kHeight, 0);
    for (const FrameSprite& s : list) {
        const Picture p = picture_of(s);
        if (p.block) {  // over the others, with nothing to know it by
            for (int y = std::max(p.top, 0); y < std::min(p.top + p.height, FrameBuffer::kHeight); ++y)
                for (int x = std::max(p.left, 0); x < std::min(p.left + p.bytes * 2, FrameBuffer::kWidth); ++x) want[std::size_t(y) * FrameBuffer::kWidth + std::size_t(x)] = 0;
            continue;
        }
        each_pixel(p, [&](std::size_t at, int v) { want[at] = std::uint8_t(colour_of(s, v)); });
    }
    int all = 0, there = 0;
    for (std::size_t i = 0; i < want.size(); ++i)
        if (want[i]) {
            ++all;
            there += fb_.pens[i] >> 6 == want[i];
        }
    return all && there * 3 >= all * 2;  // the new list's own sprites may cover some
}

// The sprites on screen, and which of them each pixel belongs to.
void OffroadMachine::build_sprites() {
    fb_.sprites.clear();
    fb_.sprite_at.assign(std::size_t(FrameBuffer::kWidth) * FrameBuffer::kHeight, 0);
    fb_.scene = 0;
    fb_.scene_pens.clear();
    fb_.board_x = fb_.board_y = -1;
    fb_.has_sprites = sprite_list_.shown != nullptr;
    if (!fb_.has_sprites) return;
    for (int t = 0; t < ram::kTrucks; ++t) {
        fb_.board.laps[t] = master_ram_[std::size_t(ram::truck(t) + ram::kLaps)];
        fb_.board.nitro[t] = master_ram_[std::size_t(ram::truck(t) + ram::kNitro)];
    }
    for (int i = 0; i < 3; ++i) {
        const std::uint8_t c = master_ram_[std::size_t((map_ ? map_->board_clock : ram::kBoardClock) + i)];
        fb_.board.clock[i] = c >= '0' && c <= '9' ? std::uint8_t(c - '0') : std::uint8_t(10);
    }
    // The slave takes a frame or more over each picture and starts on the next as soon as it is
    // handed over, so any of the last two, the one shown and the next can show. Those that
    // aren't the one shown come first, under it.
    const std::vector<FrameSprite>* next = sprite_list_.waiting.empty() ? nullptr : sprite_list_.waiting.front().second.get();
    auto gone = [this](const std::vector<FrameSprite>& list) {
        for (FrameSprite s : list) {
            s.gone = true;
            fb_.sprites.push_back(s);
        }
    };
    if (sprite_list_.older) gone(*sprite_list_.older);
    if (sprite_list_.before) gone(*sprite_list_.before);
    if (next) gone(*next);
    if (sprite_list_.standing && still_standing(*sprite_list_.standing))
        fb_.sprites.insert(fb_.sprites.end(), sprite_list_.standing->begin(), sprite_list_.standing->end());
    else
        for (const FrameSprite& s : sprite_list_.left)
            if (picture_of(s).block || still_standing({s})) fb_.sprites.push_back(s);
    fb_.sprites.insert(fb_.sprites.end(), sprite_list_.shown->begin(), sprite_list_.shown->end());
    if (fb_.sprites.size() > 255) fb_.sprites.erase(fb_.sprites.begin(), fb_.sprites.end() - 255);
    fb_.sprite_age = sprite_list_.age;
    fb_.sprite_period = next ? sprite_list_.age + sprite_list_.waiting.front().first : 1;
    for (std::size_t i = 0; i < fb_.sprites.size(); ++i) {
        FrameSprite& s = fb_.sprites[i];
        if (s.posed && !s.gone && next)
            for (const FrameSprite& n : *next)
                if (n.posed && n.flags == s.flags) {
                    s.next = n.pose;
                    s.has_next = true;
                }
        const Picture pic = picture_of(s);
        s.left = std::int16_t(pic.left);
        s.top = std::int16_t(pic.top);
        s.width = std::int16_t(pic.bytes * 2);
        s.height = std::int16_t(pic.height);
        // The Track-Pak's bank 7 holds rev 4's pictures but for two before its flags: past the
        // money bag, each is named by rev 4's number, so that HD scenes know them.
        if (version_ == GameVersion::TrackPak && (s.id & 15) == 7 && s.id > 0x4007) s.id = std::uint16_t(s.id + 0x20);
        // A block stands over the trucks: every foreground pixel of its box is its own.
        if (pic.block) {
            for (int y = std::max<int>(s.top, 0); y < std::min<int>(s.top + s.height, FrameBuffer::kHeight); ++y)
                for (int px = std::max<int>(s.left, 0); px < std::min<int>(s.left + s.width, FrameBuffer::kWidth); ++px)
                    if (const std::size_t at = std::size_t(y) * FrameBuffer::kWidth + std::size_t(px); fb_.pens[at] >> 6) fb_.sprite_at[at] = std::uint8_t(i + 1);
            continue;
        }
        each_pixel(pic, [&](std::size_t at, int) { fb_.sprite_at[at] = std::uint8_t(i + 1); });
    }
    // A custom track's scene has the whole picture, as wide as it is. The game's own pixels in
    // front of it keep only their foreground's colour: the background behind them is layout 7's,
    // whose colours would win over some of them, and it isn't what's shown.
    if (custom_race_shown()) {
        constexpr int kW = FrameBuffer::kWidth, kH = FrameBuffer::kHeight;
        const int width = std::max(custom_->screen_w, kW);
        fb_.scene = kCustomView | custom_->id;
        fb_.board_x = custom_->board_x;
        fb_.board_y = custom_->board_y;
        fb_.scene_pens.assign(std::size_t(width) * kH, 0);
        std::vector<std::uint8_t> owner(fb_.scene_pens.size(), 0);
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const std::size_t from = std::size_t(y) * kW + std::size_t(x), to = std::size_t(y) * std::size_t(width) + std::size_t(x);
                const std::uint16_t pen = fb_.pens[from];
                fb_.scene_pens[to] = pen >= 64 ? std::uint16_t(pen & 0x3c0) : 0;
                owner[to] = fb_.sprite_at[from];
            }
        fb_.sprite_at = std::move(owner);
    }
}

void OffroadMachine::begin_line(int line) {
    line_ = line;
    // Scanline DACs: the bytes at 0xa0/0xa1 of the previous line's VRAM row, unless
    // disabled through the AY port A latch.
    const std::size_t row = std::size_t(std::uint8_t(line - 1)) << 8;
    const std::uint64_t tick = line_start_cycle_ * 4;  // 6 MHz -> 24 MHz mixer ticks
    if (!(dac_control_ & 1)) mixer_.set_level(mix_master_dac_[0], tick, float(vram_[row | 0xa0]) / 64.0f - 1.0f);
    if (!(dac_control_ & 2)) mixer_.set_level(mix_master_dac_[1], tick, float(vram_[row | 0xa1]) / 64.0f - 1.0f);
    // INT on VA10: every 16 lines starting at 8, held until acknowledged.
    if ((line & 15) == 8) master_.hold_irq();
    if (line == kVblankStart) {
        if (vblank_hook) vblank_hook(vblank_hook_ctx, *this);
        snapshot_palette();
        compose_custom_picture();
        if ((in1_ & 0x0e) != 0x0e) master_.set_nmi(true);  // coin NMI
    }
}

// The two Z80s run in parallel on the board and affect each other only through I/O:
// the video RAM ports, the slave's reset/NMI/INT lines and the slave-halted input.
// Each CPU runs freely up to its next I/O instruction, and the I/O instructions are
// executed in time order (the master first on a tie). That gives the same result as
// running both CPUs in lockstep one instruction at a time. The end of each scanline
// is also a sync point, for rendering and the scanline interrupts.
void OffroadMachine::run_cpus(std::uint64_t target) {
    auto step = [this](z80::Cpu& c, int n) {
        if (step_hook) step_hook(step_hook_ctx, n, c);
        c.step();
    };
    // Up to `until` or the next I/O instruction, whichever comes first.
    auto run = [&](z80::Cpu& c, int n, std::uint64_t until) {
        if (runtime_[n]) runtime_[n]->run(c, until);
        else while (c.cycles < until && !c.next_is_io()) step(c, n);
    };
    // The I/O instruction a CPU stopped at. A runtime carries on after it up to `until`,
    // which is what the loop below would ask of that CPU next anyway.
    auto io_step = [&](z80::Cpu& c, int n, std::uint64_t until) {
        if (runtime_[n]) runtime_[n]->run_after_io(c, until);
        else step(c, n);
    };
    for (;;) {
        run(master_, 0, target);
        const bool master_waiting = master_.cycles < target;
        const std::uint64_t limit = master_waiting ? master_.cycles : target;
        run(slave_, 1, limit);
        if (slave_.cycles < limit) {
            io_step(slave_, 1, limit);   // the slave's I/O comes strictly before the master's
            continue;
        }
        if (!master_waiting) break;
        io_step(master_, 0, target);     // the slave has caught up: run the master's I/O
    }
    sound_->run_until(target);
}

bool OffroadMachine::set_first_race(int track) {
    // The order of races, 32 entries (in bank list entry 0, so its address is its ROM offset).
    if (!map_ || master_rom_.size() <= map_->race_list) return false;
    const std::uint32_t list = map_->race_list;
    if (first_race_original_ < 0) first_race_original_ = master_rom_[list];
    master_rom_[list] = std::uint8_t(track < 0 ? first_race_original_ : (track & 0x0f));
    return true;
}

bool OffroadMachine::begin_trial(int track) {
    if (trial_ || !set_first_race(track)) return false;
    trial_ = true;
    trial_battery_ = battery_;
    eeprom_.save_image(trial_eeprom_);
    std::fill(battery_.begin(), battery_.end(), std::uint8_t(0));
    return true;
}

void OffroadMachine::end_trial() {
    if (!trial_) return;
    trial_ = false;
    battery_ = trial_battery_;
    eeprom_.load_image(trial_eeprom_);
    eeprom_.take_dirty();
    battery_dirty_ = false;
    set_first_race(-1);
}

bool OffroadMachine::set_custom_track(std::shared_ptr<const track::BuiltTrack> t) {
    if (t && version_ != GameVersion::Rev4) return false;
    // The game's own bytes first, then the new track's over them.
    for (auto it = custom_undo_.rbegin(); it != custom_undo_.rend(); ++it) {
        auto& rom = it->slave ? slave_rom_ : master_rom_;
        std::copy(it->bytes.begin(), it->bytes.end(), rom.begin() + std::ptrdiff_t(it->offset));
    }
    custom_undo_.clear();
    custom_.reset();
    if (t) {
        for (const track::RomPatch& p : t->patches) {
            auto& rom = p.slave ? slave_rom_ : master_rom_;
            if (p.offset + p.bytes.size() > rom.size()) return set_custom_track(nullptr), false;
            custom_undo_.push_back({p.slave, p.offset, {rom.begin() + std::ptrdiff_t(p.offset), rom.begin() + std::ptrdiff_t(p.offset + p.bytes.size())}});
            std::copy(p.bytes.begin(), p.bytes.end(), rom.begin() + std::ptrdiff_t(p.offset));
        }
        custom_ = std::move(t);
    }
    if (runtime_[0]) runtime_[0]->set_changed_bytes(changed_code());
    compose_custom_picture();
    return true;
}

void OffroadMachine::set_runtime(int cpu, recomp::Runtime* r) {
    runtime_[cpu & 1] = r;
    if (r && (cpu & 1) == 0) r->set_changed_bytes(changed_code());
}

// Where the custom track's master ROM isn't the one the code is compiled from: its new code,
// all of it (some of its bytes are what the unused ROM there held), and any other byte that
// differs. In the slave's ROM a track changes only data.
std::vector<std::uint32_t> OffroadMachine::changed_code() const {
    std::vector<std::uint32_t> out;
    if (!custom_) return out;
    out = custom_->code_bytes;
    for (const track::RomPatch& p : custom_undo_)
        for (std::uint32_t at = p.offset; !p.slave && at < p.offset + p.bytes.size(); ++at)
            if (master_rom_[at] != (*master_original_)[at]) out.push_back(at);
    return out;
}

bool OffroadMachine::custom_race_shown() const {
    if (!custom_ || !map_) return false;
    const int routine = master_ram_[ram::kStateRoutine] | master_ram_[ram::kStateRoutine + 1] << 8;
    return routine == map_->race_routine && (master_ram_[ram::kLayout] & 7) == track::kSlot;
}

// The custom track's picture behind the game's sprites (the foreground's pens), in place of
// the tiles of the layout it stands in for.
// A widescreen track's picture is wider than the screen the game draws, which stops at 320
// pixels: the port draws the game's sprites past that itself.
void OffroadMachine::compose_custom_picture() {
    if (!custom_race_shown()) {
        fb_.direct = false;
        fb_.width = FrameBuffer::kWidth;
        return;
    }
    constexpr int kW = FrameBuffer::kWidth, kH = FrameBuffer::kHeight;
    const int width = custom_->screen_w;
    const auto& pic = custom_->picture;
    if (pic.size() < std::size_t(width) * kH) return;
    // The foreground's colours are looked up without the background's pen: some of the layout's
    // own background colours win over the sprites, and it isn't shown here. Pen 15 of the
    // foreground is the trucks' shadow: the background, darker.
    auto shade = [](std::uint32_t c) {
        auto ch = [&](int s) { return ((c >> s & 255) * 3 / 5) << s; };
        return ch(16) | ch(8) | ch(0);
    };
    fb_.xrgb.resize(std::size_t(width) * kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < width; ++x) {
            const std::uint32_t back = pic[std::size_t(y) * std::size_t(width) + std::size_t(x)];
            const int pen = x < kW ? fb_.pens[std::size_t(y) * kW + std::size_t(x)] : 0;
            fb_.xrgb[std::size_t(y) * std::size_t(width) + std::size_t(x)] =
                pen < 64 ? back : (pen >> 6) == 15 ? shade(back) : fb_.palette[std::size_t(pen & 0x3c0)];
        }
    if (width > kW && sprite_list_.shown)
        for (const FrameSprite& s : *sprite_list_.shown) {
            const std::size_t base = 0x10000 + 0x8000 * std::size_t(s.id & 15);
            const std::size_t limit = std::min(base + 0x8000, slave_rom_.size());
            auto rom = [&](int a) -> std::uint8_t {  // the bank shows at 4000
                const std::size_t at = base + std::size_t(a & 0xffff) - 0x4000;
                return (a & 0xffff) >= 0x4000 && at < limit ? slave_rom_[at] : std::uint8_t(0);
            };
            const int h = s.id & 0xfff0;
            const int x = s.x - std::int8_t(rom(h + 1));
            const bool odd = x & 1;
            const int data = odd ? rom(h + 5) | rom(h + 6) << 8 : rom(h + 2) | rom(h + 3) << 8;
            const int bytes = rom(h + (odd ? 7 : 4));
            const int left = (x >> 1) * 2, top = s.y - std::int8_t(rom(h + 8)), rows = rom(h + 9);
            if (left + bytes * 2 <= kW || left >= width) continue;
            // A truck's colour: the slave's table for it, byte for byte (page E0 + colour).
            const int colour = s.flags >> 4 & 7;
            for (int r = 0; r < rows; ++r) {
                const int y = top + r;
                if (y < 0 || y >= kH) continue;
                for (int c = 0; c < bytes; ++c) {
                    std::uint8_t v = rom(data + r * bytes + c);
                    if (colour) v = slave_ram_[std::size_t(colour) * 256 + v];
                    for (int k = 0; k < 2; ++k) {
                        const int px = left + c * 2 + k, n = k ? v & 15 : v >> 4;
                        if (!n || px < kW || px >= width) continue;
                        std::uint32_t& out = fb_.xrgb[std::size_t(y) * std::size_t(width) + std::size_t(px)];
                        out = n == 15 ? shade(pic[std::size_t(y) * std::size_t(width) + std::size_t(px)]) : fb_.palette[std::size_t(n) << 6];
                    }
                }
            }
        }
    fb_.width = width;
    fb_.direct = true;
}

bool OffroadMachine::truck_picture(int t, GhostLook& look, int& x, int& y, double& anchor_x, double& anchor_y,
                                   int& facing) const {
    const std::uint8_t* r = master_ram_.data() + leland::ram::truck(t);
    auto s16 = [&](int f) { return double(std::int16_t(r[f] | r[f + 1] << 8)); };
    const double px = s16(leland::ram::kX) / 32, py = s16(leland::ram::kY) / 32, ph = s16(leland::ram::kHeight) / 32;
    // The fit in ram-map.md, good to a few pixels; the search box is wider than a truck.
    anchor_x = px + 0.286 * py + 0.15 * ph - 68.8;
    anchor_y = 245 - 0.663 * py - 0.767 * ph;
    facing = r[0x1b];
    const int cx = int(anchor_x), cy = int(anchor_y);
    // The truck is the foreground shape nearest that point: pixels joined to it through
    // gaps of up to one pixel (the shadow included), within a box wider than any truck.
    // Dust, flags and the starter apart from it are left out.
    constexpr int kReach = 24, kSide = 2 * kReach + 1;
    const FrameBuffer& fb = frame();
    auto fg = [&](int xx, int yy) {
        return xx >= 0 && yy >= 0 && xx < FrameBuffer::kWidth && yy < FrameBuffer::kHeight && (fb.pens[std::size_t(yy * FrameBuffer::kWidth + xx)] & 0x3c0);
    };
    int seed_x = -1, seed_y = -1, best = 1 << 30;
    for (int dy = -kReach / 2; dy <= kReach / 2; ++dy)
        for (int dx = -kReach / 2; dx <= kReach / 2; ++dx)
            if (fg(cx + dx, cy + dy) && dx * dx + dy * dy < best) {
                best = dx * dx + dy * dy;
                seed_x = cx + dx;
                seed_y = cy + dy;
            }
    if (seed_x < 0) return false;
    std::array<std::uint8_t, kSide * kSide> in{};
    auto cell = [&](int xx, int yy) -> std::uint8_t* {
        const int bx = xx - (cx - kReach), by = yy - (cy - kReach);
        return bx < 0 || by < 0 || bx >= kSide || by >= kSide ? nullptr : &in[std::size_t(by * kSide + bx)];
    };
    std::vector<std::pair<int, int>> todo{{seed_x, seed_y}};
    *cell(seed_x, seed_y) = 1;
    int x0 = seed_x, y0 = seed_y, x1 = seed_x, y1 = seed_y;
    while (!todo.empty()) {
        const auto [px0, py0] = todo.back();
        todo.pop_back();
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                std::uint8_t* c = cell(px0 + dx, py0 + dy);
                if (!c || *c || !fg(px0 + dx, py0 + dy)) continue;
                *c = 1;
                todo.push_back({px0 + dx, py0 + dy});
                x0 = std::min(x0, px0 + dx);
                y0 = std::min(y0, py0 + dy);
                x1 = std::max(x1, px0 + dx);
                y1 = std::max(y1, py0 + dy);
            }
    }
    look.w = x1 - x0 + 1;
    look.h = y1 - y0 + 1;
    look.argb.assign(std::size_t(look.w) * std::size_t(look.h), 0);
    for (int yy = y0; yy <= y1; ++yy)
        for (int xx = x0; xx <= x1; ++xx)
            if (const std::uint8_t* c = cell(xx, yy); c && *c)
                look.argb[std::size_t((yy - y0) * look.w + (xx - x0))] =
                    0xff000000u | fb.palette[fb.pens[std::size_t(yy * FrameBuffer::kWidth + xx)] & 0x3ff];
    x = x0;
    y = y0;
    return true;
}

bool OffroadMachine::park_computer_trucks(bool keep_ironman) {
    using namespace offroad::leland::ram;
    if (!map_) return false;
    const int last = keep_ironman ? kTrucks - 1 : kTrucks;
    int parked = 0;
    for (int t = 1; t < last; ++t) {
        std::uint8_t* r = &master_ram_[std::size_t(truck(t))];
        const int routine = r[kRoutine] | (r[kRoutine + 1] << 8);
        if (routine == map_->truck_setup || routine == map_->truck_routine) {
            r[kRoutine] = map_->ret & 0xff;
            r[kRoutine + 1] = std::uint8_t(map_->ret >> 8);
            for (const int f : {kX, kY}) { r[f] = 0x00; r[f + 1] = 0x7f; }
            r[kHeight] = r[kHeight + 1] = 0;
        }
        if ((r[kRoutine] | (r[kRoutine + 1] << 8)) == map_->ret) ++parked;
    }
    return parked == last - 1;
}

recomp::CpuLayout OffroadMachine::code_layout(int cpu) const {
    recomp::CpuLayout l;
    if (cpu == 0) {
        l.regions.push_back({master_rom_.data(), std::uint32_t(master_rom_.size()), master_original_});
        // What a track writes over (track/custom_track.cpp): the calls to its walls' own code, the
        // world's far edge, the race's tables, some of which are taken for code, and the unused
        // ROM. One missing here would only make it slower.
        if (version_ == GameVersion::Rev4)
            l.left = {{0x3f14, 0x3f16}, {0x3f24, 0x3f26}, {0x4095, 0x4097}, {0x40a5, 0x40a7}, {0x41b2, 0x41b4}, {0x41c2, 0x41c4},
                      {0x41d2, 0x41d4}, {0x41e2, 0x41e4}, {0x4d32, 0x4d8c}, {0x532c, 0x532e}, {0x533c, 0x533e}, {0x534c, 0x534e},
                      {0x5364, 0x5366}, {0x5374, 0x5376}, {0x5404, 0x5406}, {0x5414, 0x5416}, {0x545c, 0x545e}, {0x546c, 0x546e},
                      {0x54c9, 0x54ca}, {0x7b10, 0x7b12}, {0x7b20, 0x7b22}, {0x8ff4, 0xa000}, {0xa400, 0xa458}, {0xa902, 0xa904},
                      {0xa912, 0xa914}, {0xb1ed, 0xb1ef}, {0xb1fd, 0xb1ff}, {0xb31b, 0xb31d}, {0xb32b, 0xb32d}, {0xb565, 0xb566},
                      {0xb56b, 0xb56c}, {0xbc44, 0xbc47}, {0xbcad, 0xbcb0}, {0xd200, 0xe000}};
        l.placements.push_back({0, 0x0000, 0x2000, 0x0000});
        l.placements.push_back({0, 0x2000, 0xa000, 0x2000, true});  // bank list entries 0 and 1
        l.placements.push_back({0, 0xa000, 0xe000, 0xa000});  // unless the battery RAM is shown
        for (std::uint32_t base = 0x10000; base + 0x8000 <= master_rom_.size(); base += 0x8000)
            l.placements.push_back({0, base, base + 0x8000, 0x2000});
        l.vectors = {0x0000, 0x0038, 0x0066};
    } else {
        l.regions.push_back({slave_rom_.data(), std::uint32_t(slave_rom_.size()), slave_original_});
        l.placements.push_back({0, 0x0000, 0x2000, 0x0000});
        for (std::uint32_t base = 0x10000; base + 0x8000 <= slave_rom_.size(); base += 0x8000)
            l.placements.push_back({0, base, base + 0x8000, 0x4000, base == 0x10000});
        l.vectors = {0x0000, 0x0038, 0x0066};
    }
    return l;
}

void OffroadMachine::record_tiles(bool on) {
    if (on == record_tiles_) return;
    record_tiles_ = on;
    fb_.has_spans = false;
    fb_.spans.clear();
    fb_.has_sprites = false;
    if (on && frame_ > 0) {
        build_spans();
        build_sprites();
    }
}

// The background tile layout of the frame just drawn, from each line's scroll and bank:
// the same tiles render_line drew, as runs along each line.
void OffroadMachine::build_spans() {
    fb_.spans.clear();
    for (int line = 0; line < FrameBuffer::kHeight; ++line) {
        fb_.span_line[std::size_t(line)] = std::uint32_t(fb_.spans.size());
        const int bank = line_bank_[std::size_t(line)];
        const int char_bank = ((bank >> 4) & 0x03) << 10;
        const int prom_bank = ((bank >> 3) & 1) << 13;
        const int my = (line + line_yscroll_[std::size_t(line)]) & 0x7ff;
        const int row = my >> 3;
        const int row_bits = ((row & 0x1f) << 8) | ((row & 0xe0) << 9);
        for (int x = 0; x < FrameBuffer::kWidth;) {
            const int mx = (x + line_xscroll_[std::size_t(line)]) & 0x7ff;
            const int idx = ((mx >> 3) & 0xff) | row_bits;
            const std::uint8_t p = bg_prom_[std::size_t((prom_bank | idx) & 0x1ffff)];
            const int tile = (p | ((idx >> 7) & 0x300) | char_bank) & 0xfff;
            const int len = std::min(8 - (mx & 7), FrameBuffer::kWidth - x);
            fb_.spans.push_back({std::int16_t(x), std::uint8_t(len), std::uint8_t(mx & 7), std::uint8_t(my & 7),
                                 std::uint8_t(p >> 5), std::uint16_t(tile)});
            x += len;
        }
    }
    fb_.span_line[FrameBuffer::kHeight] = std::uint32_t(fb_.spans.size());
    fb_.has_spans = true;
}

void OffroadMachine::render_line(int line) {
    std::uint16_t* dst = &fb_.pens[std::size_t(line) * FrameBuffer::kWidth];
    line_xscroll_[std::size_t(line)] = xscroll_;
    line_yscroll_[std::size_t(line)] = yscroll_;
    line_bank_[std::size_t(line)] = gfxbank_;
    const int char_bank = ((gfxbank_ >> 4) & 0x03) << 10;
    const int prom_bank = ((gfxbank_ >> 3) & 1) << 13;
    const int my = (line + yscroll_) & 0x7ff;
    const int row = my >> 3;
    const int ty = my & 7;
    const int row_bits = ((row & 0x1f) << 8) | ((row & 0xe0) << 9);
    const std::uint8_t* fg = &vram_[std::size_t(line) << 8];

#if defined(__APPLE__) && defined(__aarch64__) && !defined(OFFROAD_SCALAR_SCANLINE)
    static_assert(FrameBuffer::kWidth == 320);
    scanline_neon(dst, fg, bg_prom_.data(), tiles_.data(), xscroll_, row_bits, char_bank, prom_bank, ty);
#else
    for (int x = 0; x < FrameBuffer::kWidth; ++x) {
        const int mx = (x + xscroll_) & 0x7ff;
        const int idx = ((mx >> 3) & 0xff) | row_bits;
        const std::uint8_t p = bg_prom_[std::size_t((prom_bank | idx) & 0x1ffff)];
        const int tile = (p | ((idx >> 7) & 0x300) | char_bank) & 0xfff;
        const int pen_bg = ((p >> 5) << 3) | tiles_[std::size_t(tile) * 64 + std::size_t(ty) * 8 + std::size_t(mx & 7)];
        const std::uint8_t f = fg[x >> 1];
        const int pen_fg = (x & 1) ? ((f & 0x0f) << 6) : ((f & 0xf0) << 2);
        dst[x] = std::uint16_t((pen_bg & 0x3f) | pen_fg);
    }
#endif
}

std::uint64_t OffroadMachine::sync_hash() const {
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a over both CPUs' RAM
    for (const std::uint8_t b : master_ram_) h = (h ^ b) * 1099511628211ull;
    for (const std::uint8_t b : slave_ram_) h = (h ^ b) * 1099511628211ull;
    return h;
}

void OffroadMachine::snapshot_palette() {
    for (int i = 0; i < 1024; ++i) fb_.palette[std::size_t(i)] = bgr233_to_xrgb(palette_ram_[std::size_t(i)]);
}

} // namespace offroad::leland

// --- save states ----------------------------------------------------------------------------

namespace offroad::leland {

namespace {
// Bump whenever any serialize() list changes.
constexpr std::uint32_t kStateVersion = 2;  // 2: each line's scroll and tile bank
}

void OffroadMachine::serialize(StateIO& s) {
    s.mark(state_tag("MAIN"));
    s.io(master_ram_, slave_ram_, palette_ram_, battery_, vram_);
    s.io(alt_bank_, slave_bank_, top_board_bank_, sound_port_bank_, gfx_control_, gfxbank_, dac_control_,
         analog_result_, palette_view_, xscroll_, yscroll_);
    for (auto& p : vram_port_) s.io(p.addr, p.latch, p.buffer);
    s.io(dial_last_input_, dial_last_result_, in0_, in1_, in3_base_, pedal_, dial_pos_, dial_frac_);
    s.io(line_, cycle_frac_, line_start_cycle_, frame_, fb_.pens, fb_.palette);
    if (io_version_ >= 2) {
        s.io(line_xscroll_, line_yscroll_, line_bank_);
    } else {  // a version 1 state: the scroll and bank at the end of the frame, on every line
        line_xscroll_.fill(xscroll_);
        line_yscroll_.fill(yscroll_);
        line_bank_.fill(gfxbank_);
    }
    s.mark(state_tag("CPUS"));
    master_.serialize(s);
    slave_.serialize(s);
    s.mark(state_tag("DEVS"));
    eeprom_.serialize(s);
    ay_.serialize(s);
    mixer_.serialize(s);
    sound_->serialize(s);
    s.mark(state_tag("END "));
    if (s.loading() && s.ok()) s.check(state_ok());
}

// Each part has checked its own values (StateIO::check). These are the ones that go together:
// clocks that are far apart would make one part run for ages to catch up with the others.
bool OffroadMachine::state_ok() const {
    constexpr std::uint64_t kSlack = 150'000;  // more than a frame of the Z80s
    unsigned pens = 0;
    for (const std::uint16_t p : fb_.pens) pens |= p;
    for (const float f : dial_frac_)
        if (!(std::abs(f) < 1.0f)) return false;
    return pens < fb_.palette.size() && line_ >= 0 && line_ < kTotalLines && cycle_frac_ < kLineDenominator &&
           line_start_cycle_ < kStateMaxClock && clock_near(master_.cycles, line_start_cycle_, kSlack) &&
           clock_near(slave_.cycles, line_start_cycle_, kSlack) &&
           clock_near(mixer_.now(), line_start_cycle_ * 4, kSlack * 4) && eeprom_.times_ok(master_.cycles) &&
           sound_->state_ok(line_start_cycle_);
}

bool OffroadMachine::save_state(std::vector<std::uint8_t>& out) {
    StateIO s = StateIO::saver();
    std::uint32_t magic = state_tag("ORST"), version = kStateVersion;
    std::uint32_t rom_size = rom_id();
    s.io(magic, version, rom_size);
    serialize(s);
    out = std::move(s.buffer());
    return true;
}

bool OffroadMachine::load_state(const std::uint8_t* data, std::size_t size) {
    // Check the header, then load into a scratch copy of the header fields first: a
    // state is only applied when the whole stream reads back in step.
    StateIO check = StateIO::loader(data, size);
    std::uint32_t magic = 0, version = 0, rom_size = 0;
    check.io(magic, version, rom_size);
    if (!check.ok() || magic != state_tag("ORST") || version < 1 || version > kStateVersion ||
        rom_size != rom_id())
        return false;

    std::vector<std::uint8_t> undo;
    save_state(undo);
    const bool battery_was = battery_dirty_, eeprom_was = eeprom_.take_dirty();
    StateIO s = StateIO::loader(data, size);
    s.io(magic, version, rom_size);
    io_version_ = version;
    serialize(s);
    io_version_ = kStateVersion;
    if (!s.ok() || s.position() != size) {
        StateIO back = StateIO::loader(undo.data(), undo.size());
        back.io(magic, version, rom_size);
        serialize(back);
        rebuild_maps();
        battery_dirty_ = battery_was;
        eeprom_.set_dirty(eeprom_was);
        if (record_tiles_) build_spans();  // the sprite list never changed
        return false;
    }
    std::vector<float> stale;  // sound from before the load
    mixer_.drain(stale);
    rebuild_maps();
    sprite_list_recall();
    if (record_tiles_) {
        build_spans();
        build_sprites();
    }
    return true;
}

// Whether the game in the state just loaded can carry on with `battery` for its records.
bool OffroadMachine::can_take_records(const std::vector<std::uint8_t>& battery) const {
    // docs/ram-map.md, Player records: a mark, then 165 records, each known by its bytes 2-7.
    constexpr std::size_t kRecords = 0x2c, kRecordSize = 99, kRecordCount = 165, kKey = 2, kKeySize = 6;
    auto in_use = [](const std::vector<std::uint8_t>& b) { return b[0] == 0xa5 && b[1] == 0x5a; };
    // Not on a version whose RAM isn't known, in the middle of a write, or while the game is
    // still setting the battery RAM up. And new, empty records are no reason to lose any.
    if (!map_ || !eeprom_.idle() || (alt_bank_ & 7) == 1 || !in_use(battery_) || !in_use(battery)) return false;
    if (attract_mode()) return true;
    // A player in the game has a place in the list from when they gave their initials, and
    // their record goes back there when the game is over: it must still be theirs.
    for (std::size_t r = 0; r < kRecordCount; ++r) {
        const std::size_t key = kRecords + r * kRecordSize + kKey;
        static constexpr std::uint8_t kNobody[kKeySize] = {'A', 'A', 'A', 0xff, 0, 0};
        if (std::memcmp(&battery_[key], kNobody, kKeySize) != 0 && std::memcmp(&battery_[key], &battery[key], kKeySize) != 0) return false;
    }
    return true;
}

Machine::SlotLoad OffroadMachine::load_state_keeping_records(const std::uint8_t* data, std::size_t size) {
    // A trial's records are thrown away; the player's are set aside, where no state reaches.
    if (trial_) return load_state(data, size) ? SlotLoad::RecordsKept : SlotLoad::Refused;
    const std::vector<std::uint8_t> battery = battery_;
    std::uint8_t cells[128];
    eeprom_.save_image(cells);
    const bool battery_was = battery_dirty_, eeprom_was = eeprom_.take_dirty();
    eeprom_.set_dirty(eeprom_was);
    if (!load_state(data, size)) return SlotLoad::Refused;
    if (!can_take_records(battery)) return SlotLoad::StateRecords;
    std::copy(battery.begin(), battery.end(), battery_.begin());  // in place: the page table points at it
    battery_dirty_ = battery_was;
    eeprom_.load_image(cells);
    eeprom_.set_dirty(eeprom_was);
    // The game writes the EEPROM from its copy, which would bring the old counts back.
    for (int i = 0; i < Eeprom93C46::kCells; ++i) {
        const std::size_t at = std::size_t(map_->eeprom_copy + i * 2);
        const std::uint16_t v = std::uint16_t(~eeprom_.cell(i));
        master_ram_[at] = std::uint8_t(v);
        master_ram_[at + 1] = std::uint8_t(v >> 8);
    }
    return SlotLoad::RecordsKept;
}

void OffroadMachine::rebuild_maps() {
    update_master_bank();
    update_palette_view();
    set_slave_bank(slave_bank_);
    battery_dirty_ = true;
}

} // namespace offroad::leland
