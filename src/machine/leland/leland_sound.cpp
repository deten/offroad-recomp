#include "machine/leland/leland_sound.h"

#include <algorithm>

namespace offroad::leland {

namespace {
constexpr std::uint64_t kPitPeriod = 2;  // 4 MHz PIT clocks on the 8 MHz CPU time base
constexpr float kDacGain = 0.2f;         // AD7524 -> speaker (MAME mix levels)
constexpr float kDac9Gain = 1.0f;        // AD7533 -> speaker

// Where each version's sound program is, by the FNV-1a hash of its code and command table. They
// are the same program, with other sounds: their numbers from 20 up are the music's instruments
// and drums, and then come effects.
constexpr std::uint32_t kProgramSize = 0x39b9;
constexpr struct { std::uint32_t at; std::uint64_t hash; std::uint8_t effects; } kPrograms[] = {
    {0xfabe0, 0x7d21462e6f876d76ull, 0x30},  // revision 4
    {0xfacc0, 0xc725ce58a962e9caull, 0x30},  // revision 3
    {0xfaf70, 0x759cddc7d5a7c897ull, 0x2b},  // Track-Pak
};
// Where it keeps what it plays: offsets into the board's RAM, reached through DS = 1C00.
constexpr std::uint32_t kVoices = 0x482, kVoiceSize = 0x20, kVoiceNote = 0x1a;
constexpr std::uint32_t kMixList = 0x6de;  // the notes mixed into the 10-bit DAC, first one
constexpr std::uint32_t kNoteSound = 0x02, kNoteNext = 0x0c, kNoteScript = 0x0e, kNoteData = 0x10, kNoteBias = 0x16;
constexpr int kMixNotes = 6;
} // namespace

LelandSoundBoard::LelandSoundBoard(const std::vector<std::uint8_t>& rom, audio::Mixer* mixer)
    : rom_(rom), mixer_(mixer) {
    rom_.resize(0x100000, 0xff);

    bus_.ctx = this;
    bus_.mem_r8 = mem_r8;
    bus_.mem_w8 = mem_w8;
    bus_.mem_r16 = mem_r16;
    bus_.mem_w16 = mem_w16;
    bus_.io_r16 = io_r16;
    bus_.io_w16 = io_w16;
    bus_.chip_select = chip_select_cb;
    bus_.tmrout = tmrout_cb;
    cpu_.bus = &bus_;
    map_memory();

    for (int i = 0; i < 2; ++i) {
        pit_link_[i] = {this, i};
        pit_[i].init(kPitPeriod, &pit_link_[i], pit_out);
    }

    for (const auto& p : kPrograms) {
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (std::uint32_t i = 0; i < kProgramSize; ++i) hash = (hash ^ rom_[p.at + i]) * 0x100000001b3ull;
        if (hash == p.hash) {
            program_ = p.at;
            first_effect_ = p.effects;
        }
    }

    if (mixer_) {
        for (int i = 0; i < 6; ++i) mix_dac_[i] = mixer_->add_source(kDacGain);
        mix_dac9_ = mixer_->add_source(kDac9Gain);
        for (int i = 0; i < 6; ++i) mix_dac_music_[i] = mixer_->add_source(kDacGain);
        mix_dac9_music_ = mixer_->add_source(kDac9Gain);
    }

    last_control_ = 0xf8;
    device_reset();
}

void LelandSoundBoard::map_memory() {
    for (std::uint32_t page = 0; page < 256; ++page) {
        const std::uint32_t a = page << 12;
        if (a < 0x20000) {  // 16 KB RAM mirrored through 0x1ffff
            bus_.rd[page] = ram_.data() + (a & 0x3fff);
            bus_.wr[page] = ram_.data() + (a & 0x3fff);
        } else {
            bus_.rd[page] = rom_.data() + a;
            bus_.wr[page] = nullptr;  // writes to ROM are dropped by mem_w8
        }
    }
    if (peripheral_active_ && peripheral_in_memory_) {
        for (std::uint32_t a = peripheral_base_ & ~0xfffu; a < peripheral_base_ + 0x300; a += 0x1000) {
            bus_.rd[(a >> 12) & 0xff] = nullptr;
            bus_.wr[(a >> 12) & 0xff] = nullptr;
        }
    }
}

void LelandSoundBoard::serialize(StateIO& s) {
    s.mark(state_tag("SND "));
    s.io(ram_, dac_value_, dac_volume_, dac9_value_, peripheral_, peripheral_base_, peripheral_active_,
         peripheral_in_memory_, last_control_, clock_active_, command_, response_);
    cpu_.serialize(s);
    pit_[0].serialize(s);
    pit_[1].serialize(s);
    s.check(peripheral_base_ <= 0xfffff && clock_active_ >= 0 && clock_active_ <= 0xff);
    if (s.loading() && s.ok()) map_memory();
}

bool LelandSoundBoard::state_ok(std::uint64_t master_cycles) const {
    return clock_near(cpu_.cycles, master_cycles * 4 / 3, 200'000) && pit_[0].state_ok(cpu_.cycles) &&
           pit_[1].state_ok(cpu_.cycles);
}

void LelandSoundBoard::device_reset() {
    // Resetting the board resets everything on it: CPU, PITs (latch contents and DAC
    // levels are kept, as in MAME, whose memory-map changes also persist).
    cpu_.reset();
    pit_[0].reset(cpu_.cycles);
    pit_[1].reset(cpu_.cycles);
    last_control_ = 0xf8;
    clock_active_ = 0;
}

void LelandSoundBoard::reset() {
    device_reset();
}

void LelandSoundBoard::control_w(std::uint8_t data) {
    const std::uint8_t diff = (last_control_ ^ data) & 0xf8;
    if (diff == 0) return;
    last_control_ = data;
    cpu_.set_reset(!(data & 0x80));
    cpu_.set_test(!(data & 0x10));
    // NMI (bit 6) is deliberately not connected: MAME found that forcing it breaks the
    // sound program, and the master only uses it as a last-resort timeout.
    cpu_.set_int0((data & 0x20) != 0);
    cpu_.set_int1((data & 0x08) != 0);
    if ((diff & 0x80) && (data & 0x80)) device_reset();
}

void LelandSoundBoard::command_lo_w(std::uint8_t v) { command_ = std::uint16_t((command_ & 0xff00) | v); }
void LelandSoundBoard::command_hi_w(std::uint8_t v) { command_ = std::uint16_t((command_ & 0x00ff) | (v << 8)); }

void LelandSoundBoard::run_until(std::uint64_t master_cycles) {
    const std::uint64_t target = master_cycles * 4 / 3;  // 6 MHz -> 8 MHz
    while (cpu_.cycles < target) {
        const std::uint64_t next = std::min({target, pit_[0].next_event(), pit_[1].next_event()});
        if (next > cpu_.cycles) cpu_.run_until(next);
        pit_[0].update(cpu_.cycles);
        pit_[1].update(cpu_.cycles);
    }
    if (mixer_) mixer_->advance_to(mixer_tick());
}

// --- audio -----------------------------------------------------------------------------------

void LelandSoundBoard::set_sound_mix(float music, float effects) {
    if (!mixer_ || !program_) return;
    for (int i = 0; i < 6; ++i) {
        mixer_->set_gain(mix_dac_[i], kDacGain * effects);
        mixer_->set_gain(mix_dac_music_[i], kDacGain * music);
    }
    mixer_->set_gain(mix_dac9_, kDac9Gain * effects);
    mixer_->set_gain(mix_dac9_music_, kDac9Gain * music);
}

// A note carries the number of the sound it plays. The music player only starts its instruments
// and drums (20-2E, or 20-2A in the Track-Pak), and the master's commands only start others.
bool LelandSoundBoard::music_note(std::uint16_t note) const {
    const std::uint8_t sound = ram_[(note + kNoteSound) & 0x3fff];
    return note != 0 && sound >= 0x20 && sound < first_effect_;
}

// The music's share of the 10-bit DAC, whose value is 0x200 plus each listed note's sample
// less its bias. The program moves every note on to its next sample before it writes the sum.
LelandSoundBoard::Dac9 LelandSoundBoard::split_dac9() const {
    Dac9 split;
    std::uint16_t note = ram16(kMixList);
    for (int n = 0; note != 0 && n < kMixNotes; ++n, note = ram16(note + kNoteNext)) {
        if (!music_note(note)) {
            split.effects = true;
            continue;
        }
        const std::uint16_t at = ram16(note + kNoteData), segment = ram16(note + kNoteData + 2);
        // A note that has just moved on to a new piece of sample is still at its start: the
        // last piece's final sample is gone, and the first of the new one stands in for it.
        const std::uint32_t entry = program_ + std::uint16_t(ram16(note + kNoteScript) - 4);
        const bool at_start = entry + 1 < rom_.size() && at == (rom_[entry] | (rom_[entry + 1] << 8));
        const std::uint32_t sample = ((std::uint32_t(segment) << 4) + at - (at_start ? 0 : 1)) & 0xfffff;
        split.music += (sample < 0x20000 ? ram_[sample & 0x3fff] : rom_[sample]) - ram_[(note + kNoteBias) & 0x3fff];
    }
    return split;
}

// `starting`: the 16-bit write that begins a note, made just before the note is put in the
// voice's record, while SI points to it.
void LelandSoundBoard::emit_dac(int dac, bool starting) {
    if (!mixer_) return;
    // Volume DAC (8-bit binary weighted, range 0..1, gain 2) sets both rails of the AD7524.
    const float vref = float(dac_volume_[dac]) / 128.0f;
    const float level = vref * (float(dac_value_[dac]) / 128.0f - 1.0f);
    const bool music = program_ && music_note(starting ? cpu_.reg(i186::Cpu::SI)
                                                             : ram16(kVoices + std::uint32_t(dac) * kVoiceSize + kVoiceNote));
    mixer_->set_level(mix_dac_[dac], mixer_tick(), music ? 0.0f : level);
    mixer_->set_level(mix_dac_music_[dac], mixer_tick(), music ? level : 0.0f);
}

void LelandSoundBoard::emit_dac9() {
    if (!mixer_) return;
    const int total = (dac9_value_ & 0x3ff) - 0x200;
    int music = 0;
    if (program_) {
        const Dac9 split = split_dac9();
        // A note that has just ended is off the list but still in the sum, which may then be
        // held: with no effect in it, now or just before, the sum is all music.
        music = split.effects || mixer_->level(mix_dac9_) != 0.0f ? split.music : total;
    }
    mixer_->set_level(mix_dac9_, mixer_tick(), float(total - music) / 512.0f);
    mixer_->set_level(mix_dac9_music_, mixer_tick(), float(music) / 512.0f);
}

// --- I/O --------------------------------------------------------------------------------------

void LelandSoundBoard::dac_w(std::uint32_t offset, std::uint16_t data, std::uint16_t mask) {
    const int dac = int(offset & 7);
    const bool starting = mask == 0xffff;
    if (mask & 0x00ff) {
        if ((offset & 0x60) == 0x40) cpu_.set_drq(0, false);
        else if ((offset & 0x60) == 0x60) cpu_.set_drq(1, false);
        if (dac < 6) {
            dac_value_[dac] = std::uint8_t(data);
            emit_dac(dac, starting);
        }
        set_clock_line(dac, 0);
    }
    if ((mask & 0xff00) && dac < 6) {
        dac_volume_[dac] = std::uint8_t(data >> 8);
        emit_dac(dac, starting);
    }
}

std::uint16_t LelandSoundBoard::peripheral_r(std::uint32_t offset, std::uint16_t mask) {
    const int select = int(offset >> 6);
    offset &= 0x3f;
    switch (select) {
    case 0: return std::uint16_t((clock_active_ >> 1) & 0x3e);
    case 1: return command_;
    case 2:
        if (mask & 0x00ff) return pit_[0].read(int(offset & 3), cpu_.current_cycle());
        break;
    case 3:
        if (mask & 0x00ff) return pit_[1].read(int(offset & 3), cpu_.current_cycle());
        break;
    default: break;
    }
    return 0xffff;
}

void LelandSoundBoard::peripheral_w(std::uint32_t offset, std::uint16_t data, std::uint16_t mask) {
    const int select = int(offset >> 6);
    offset &= 0x3f;
    switch (select) {
    case 1: response_ = std::uint8_t(data); break;
    case 2:
        if (mask & 0x00ff) pit_[0].write(int(offset & 3), std::uint8_t(data), cpu_.current_cycle());
        break;
    case 3:
        if (mask & 0x00ff) pit_[1].write(int(offset & 3), std::uint8_t(data), cpu_.current_cycle());
        break;
    case 4:
        if (mask == 0xffff) {
            dac9_value_ = data;
            emit_dac9();
            set_clock_line(6, 0);
        }
        break;
    default: break;
    }
}

void LelandSoundBoard::chip_select(int offset, std::uint16_t data) {
    switch (offset) {
    case 2: peripheral_ = data; break;
    case 4: {
        std::uint32_t base = std::uint32_t(peripheral_ & 0xffc0) << 4;
        peripheral_in_memory_ = (data & 0x40) != 0;
        if (!peripheral_in_memory_) base &= 0xffff;
        peripheral_base_ = base;
        peripheral_active_ = true;
        map_memory();
        break;
    }
    default: break;
    }
}

// --- bus callbacks -----------------------------------------------------------------------------

std::uint8_t LelandSoundBoard::mem_r8(void* ctx, std::uint32_t a) {
    auto* b = static_cast<LelandSoundBoard*>(ctx);
    a &= 0xfffff;
    if (b->peripheral_in_memory_ && b->in_peripheral(a)) {
        const std::uint16_t mask = (a & 1) ? 0xff00 : 0x00ff;
        const std::uint16_t w = b->peripheral_r((a - b->peripheral_base_) >> 1, mask);
        return std::uint8_t((a & 1) ? (w >> 8) : w);
    }
    if (a < 0x20000) return b->ram_[a & 0x3fff];
    return b->rom_[a];
}

void LelandSoundBoard::mem_w8(void* ctx, std::uint32_t a, std::uint8_t v) {
    auto* b = static_cast<LelandSoundBoard*>(ctx);
    a &= 0xfffff;
    if (b->peripheral_in_memory_ && b->in_peripheral(a)) {
        const bool odd = (a & 1) != 0;
        b->peripheral_w((a - b->peripheral_base_) >> 1, odd ? std::uint16_t(v << 8) : v, odd ? 0xff00 : 0x00ff);
        return;
    }
    if (a < 0x20000) b->ram_[a & 0x3fff] = v;
}

std::uint16_t LelandSoundBoard::mem_r16(void* ctx, std::uint32_t a, std::uint16_t mask) {
    auto* b = static_cast<LelandSoundBoard*>(ctx);
    a &= 0xffffe;
    if (b->peripheral_in_memory_ && b->in_peripheral(a)) return b->peripheral_r((a - b->peripheral_base_) >> 1, mask);
    const std::uint8_t lo = mem_r8(ctx, a), hi = mem_r8(ctx, a + 1);
    return std::uint16_t(lo | (hi << 8));
}

void LelandSoundBoard::mem_w16(void* ctx, std::uint32_t a, std::uint16_t v, std::uint16_t mask) {
    auto* b = static_cast<LelandSoundBoard*>(ctx);
    a &= 0xffffe;
    if (b->peripheral_in_memory_ && b->in_peripheral(a)) {
        b->peripheral_w((a - b->peripheral_base_) >> 1, v, mask);
        return;
    }
    if (mask & 0x00ff) mem_w8(ctx, a, std::uint8_t(v));
    if (mask & 0xff00) mem_w8(ctx, a + 1, std::uint8_t(v >> 8));
}

std::uint16_t LelandSoundBoard::io_r16(void* ctx, std::uint16_t port, std::uint16_t mask) {
    auto* b = static_cast<LelandSoundBoard*>(ctx);
    if (!b->peripheral_in_memory_ && b->in_peripheral(port))
        return b->peripheral_r(std::uint32_t(port - b->peripheral_base_) >> 1, mask);
    return 0;
}

void LelandSoundBoard::io_w16(void* ctx, std::uint16_t port, std::uint16_t v, std::uint16_t mask) {
    auto* b = static_cast<LelandSoundBoard*>(ctx);
    if (!b->peripheral_in_memory_ && b->in_peripheral(port)) {
        b->peripheral_w(std::uint32_t(port - b->peripheral_base_) >> 1, v, mask);
        return;
    }
    b->dac_w(std::uint32_t(port) >> 1, v, mask);
}

void LelandSoundBoard::chip_select_cb(void* ctx, int offset, std::uint16_t data) {
    static_cast<LelandSoundBoard*>(ctx)->chip_select(offset, data);
}

void LelandSoundBoard::tmrout_cb(void* ctx, int which, int state) {
    if (which == 0) static_cast<LelandSoundBoard*>(ctx)->set_clock_line(6, state);
}

void LelandSoundBoard::pit_out(void* ctx, int counter, int state) {
    auto* link = static_cast<PitLink*>(ctx);
    LelandSoundBoard* b = link->board;
    if (link->pit == 0) {
        if (counter == 0) b->cpu_.set_drq(0, state != 0);
        else if (counter == 1) b->cpu_.set_drq(1, state != 0);
        else b->set_clock_line(2, state);
    } else {
        b->set_clock_line(3 + counter, state);
    }
}

} // namespace offroad::leland
