#include "machine/snes/apu.h"

#include <algorithm>
#include <cmath>

namespace offroad::snes {

namespace {
constexpr int kCyclesPerSample = Apu::kClockHz / Apu::kSampleRate;  // 32
constexpr int kTimerPeriod[3] = {128, 128, 16};                      // 8 kHz, 8 kHz, 64 kHz
// The boot ROM clears the direct page before it says it's ready, which takes about this long.
constexpr int kClearCycles = 2400;

// The game's sound program: eight tracks, one per voice. A song loads all eight; an effect
// takes over one of the last two, or three in the European and Japanese cartridges' newer
// program. The start of its routine that starts an effect tells which program it is.
struct SoundProgram {
    std::uint16_t effect_start;
    std::uint8_t effect_code[24];
    std::uint16_t effect_low, effect_high;  // where each effect's track is
    int first_voice;                        // the first an effect can take over
};
constexpr SoundProgram kPrograms[] = {
    {0x04ce,
      {0xfd, 0xe5, 0xfd, 0x02, 0xf0, 0x13, 0xe5, 0xff, 0x02, 0xf0, 0x1a, 0xf6,
      0x80, 0x10, 0x65, 0x00, 0x03, 0xb0, 0x06, 0x65, 0x01, 0x03, 0xb0, 0x0d},
     0x1060, 0x1070, 6},
    {0x04bc,
     {0xfd, 0xe5, 0xfd, 0x02, 0xf0, 0x1f, 0xe5, 0xff, 0x02, 0xf0, 0x26, 0xf6,
      0x80, 0x14, 0x65, 0xc3, 0x02, 0xb0, 0x12, 0x65, 0xc5, 0x02, 0xb0, 0x19},
     0x1460, 0x1470, 5},
};
constexpr std::uint16_t kTrackPointer = 0x30;                        // two bytes per track

const SoundProgram* program_in(const std::uint8_t* ram) {
    for (const SoundProgram& p : kPrograms)
        if (std::equal(std::begin(p.effect_code), std::end(p.effect_code), ram + p.effect_start)) return &p;
    return nullptr;
}
} // namespace

Apu::Apu() : dsp_(ram_.data()) {
    bus_.ctx = this;
    bus_.read = &Apu::bus_read;
    bus_.write = &Apu::bus_write;
    cpu_.bus = &bus_;
    reset();
}

void Apu::reset() {
    ram_.fill(0);
    dsp_.reset();
    for (Timer& t : timers_) t = Timer{};
    control_ = 0xb0;
    dsp_addr_ = 0;
    std::fill(std::begin(to_apu_), std::end(to_apu_), std::uint8_t(0));
    std::fill(std::begin(to_cpu_), std::end(to_cpu_), std::uint8_t(0));
    cycle_ = 0;
    sample_phase_ = 0;
    out_.clear();
    cpu_ = spc700::Cpu{};
    cpu_.bus = &bus_;
    start_ = 0;
    uploaded_ = uploads_ = 0;
    enter_loader();
}

std::uint8_t Apu::bus_read(void* ctx, std::uint16_t a) { return static_cast<Apu*>(ctx)->read(a); }
void Apu::bus_write(void* ctx, std::uint16_t a, std::uint8_t v) { static_cast<Apu*>(ctx)->write(a, v); }

std::uint8_t Apu::read(std::uint16_t a) {
    if (a < 0xf0 || a > 0xff) return ram_[a];  // the boot ROM's area reads as RAM: there is no ROM here
    switch (a) {
        case 0xf2: return dsp_addr_;
        case 0xf3: return dsp_.read(dsp_addr_);
        case 0xf4: case 0xf5: case 0xf6: case 0xf7: return to_apu_[a - 0xf4];
        case 0xf8: case 0xf9: return ram_[a];
        case 0xfd: case 0xfe: case 0xff: {  // reading a counter clears it
            Timer& t = timers_[a - 0xfd];
            const std::uint8_t v = t.counter;
            t.counter = 0;
            return v;
        }
        default: return 0;  // the write-only registers
    }
}

void Apu::write(std::uint16_t a, std::uint8_t v) {
    ram_[a] = v;  // writes reach the RAM under the registers too
    if (a < 0xf0 || a > 0xff) return;
    switch (a) {
        case 0xf1:
            for (int i = 0; i < 3; ++i) {
                const bool on = (v >> i) & 1;
                if (on && !timers_[i].on) {
                    timers_[i].stage = 0;
                    timers_[i].counter = 0;
                }
                timers_[i].on = on;
            }
            if (v & 0x10) to_apu_[0] = to_apu_[1] = 0;
            if (v & 0x20) to_apu_[2] = to_apu_[3] = 0;
            control_ = v;
            break;
        case 0xf2: dsp_addr_ = v; break;
        case 0xf3: dsp_.write(dsp_addr_, v); break;
        case 0xf4: case 0xf5: case 0xf6: case 0xf7: to_cpu_[a - 0xf4] = v; break;
        case 0xfa: case 0xfb: case 0xfc: timers_[a - 0xfa].target = v; break;
        default: break;
    }
}

void Apu::tick(int cycles) {
    for (int i = 0; i < 3; ++i) {
        Timer& t = timers_[i];
        t.divider -= cycles;
        while (t.divider <= 0) {
            t.divider += kTimerPeriod[i];
            if (t.on && ++t.stage == t.target) {  // a target of 0 counts 256
                t.stage = 0;
                t.counter = (t.counter + 1) & 15;
            }
        }
    }
    sample_phase_ += cycles;
    while (sample_phase_ >= kCyclesPerSample) {
        sample_phase_ -= kCyclesPerSample;
        if (music_gain_ != 256 || effects_gain_ != 256) dsp_.set_gains(effect_voices(), effects_gain_, music_gain_);
        std::int16_t l, r;
        dsp_.sample(&l, &r);
        out_.push_back(l);
        out_.push_back(r);
    }
}

bool Apu::splits_sound() const {
    return loader_ != Loader::Off || program_in(ram_.data()) != nullptr;
}

void Apu::set_sound_mix(float music, float effects) {
    if (!splits_sound()) music = effects = 1.0f;
    music_gain_ = int(std::lround(music * 256.0f));
    effects_gain_ = int(std::lround(effects * 256.0f));
    if (music_gain_ == 256 && effects_gain_ == 256) dsp_.set_gains(0, 256, 256);
}

// The voices playing an effect: those of the last tracks while they read the effects' data,
// which lies past every song's.
std::uint8_t Apu::effect_voices() const {
    const SoundProgram* program = program_in(ram_.data());
    if (!program) return 0;
    const int first = ram_[program->effect_low + 1u] | ram_[program->effect_high + 1u] << 8;  // effect 1 is the lowest
    std::uint8_t mask = 0;
    for (int v = program->first_voice; v < 8; ++v) {
        const int at = ram_[std::size_t(kTrackPointer + v * 2)] | ram_[std::size_t(kTrackPointer + v * 2 + 1)] << 8;
        if (at >= first) mask |= std::uint8_t(1 << v);
    }
    return mask;
}

void Apu::drain(std::vector<std::int16_t>& out) {
    out.insert(out.end(), out_.begin(), out_.end());
    out_.clear();
}

// --- the loader that stands in for the boot ROM --------------------------------------------

void Apu::enter_loader() {
    for (int i = 1; i <= 0xef; ++i) ram_[std::size_t(i)] = 0;
    cpu_.sp = 0xef;
    loader_ = Loader::Clearing;
    clear_left_ = kClearCycles;
}

// The boot ROM's loop, over the given number of cycles. Ports don't change while the unit
// catches up to the main CPU, so acting on them once per catch-up is the same as polling
// them all along. Like the ROM, it reads the data ports a few cycles after it sees the
// count change: a 16-bit write from the main CPU puts the count in port 0 just before the
// data in port 1.
void Apu::loader_step(int cycles) {
    constexpr int kReadDelay = 4;
    switch (loader_) {
        case Loader::Clearing:
            clear_left_ -= cycles;
            if (clear_left_ > 0) return;
            to_cpu_[0] = 0xaa;
            to_cpu_[1] = 0xbb;
            loader_ = Loader::Ready;
            return;
        case Loader::Ready:
            if (to_apu_[0] != 0xcc) return;
            loader_ = Loader::Block;
            clear_left_ = kReadDelay;
            [[fallthrough]];
        case Loader::Block: {  // the block's address, then receive it or start the program
            clear_left_ -= cycles;
            if (clear_left_ > 0) return;
            address_ = std::uint16_t(to_apu_[2] | to_apu_[3] << 8);
            write(0x00, std::uint8_t(address_));
            write(0x01, std::uint8_t(address_ >> 8));
            const std::uint8_t kick = to_apu_[0], more = to_apu_[1];
            to_cpu_[0] = kick;
            if (more == 0) {
                start_ = address_;
                ++uploads_;
                cpu_.pc = address_;
                cpu_.a = cpu_.x = cpu_.y = 0;
                cpu_.psw = spc700::Z;
                cpu_.halted = false;
                loader_ = Loader::Off;
                return;
            }
            expected_ = 0;
            loader_ = Loader::Receiving;
            return;
        }
        case Loader::Receiving: {
            const std::uint8_t port0 = to_apu_[0];
            if (port0 == expected_) {
                loader_ = Loader::Byte;
            } else if (std::int8_t(expected_ - port0) < 0) {  // ahead of the count: a new block
                loader_ = Loader::Block;
            } else {
                return;
            }
            clear_left_ = kReadDelay;
            loader_step(cycles);
            return;
        }
        case Loader::Byte:  // the next byte
            clear_left_ -= cycles;
            if (clear_left_ > 0) return;
            write(address_, to_apu_[1]);
            to_cpu_[0] = expected_;
            address_ = std::uint16_t(address_ + 1);
            ++expected_;
            ++uploaded_;
            loader_ = Loader::Receiving;
            return;
        case Loader::Off: return;
    }
}

void Apu::run_until(std::uint64_t target) {
    while (cycle_ < target) {
        if (loader_ != Loader::Off) {
            const int n = int(std::min<std::uint64_t>(target - cycle_, 64));
            loader_step(n);
            tick(n);
            cycle_ += std::uint64_t(n);
            continue;
        }
        if (cpu_.pc == 0xffc0 && (control_ & 0x80)) {  // back into the boot ROM
            enter_loader();
            continue;
        }
        const int c = cpu_.step();
        tick(c);
        cycle_ += std::uint64_t(c);
    }
}

void Apu::serialize(StateIO& st) {
    st.mark(0x41505531);  // "APU1"
    st.io(ram_);
    cpu_.serialize(st);
    dsp_.serialize(st);
    for (Timer& t : timers_) st.io(t.on, t.target, t.stage, t.counter, t.divider);
    st.io(control_, dsp_addr_, to_apu_, to_cpu_, cycle_, sample_phase_);
    st.io(loader_, address_, expected_, start_, uploaded_, uploads_, clear_left_);
    for (int i = 0; i < 3; ++i)
        st.check(timers_[i].counter <= 15 && timers_[i].divider > 0 && timers_[i].divider <= kTimerPeriod[i]);
    st.check(sample_phase_ >= 0 && sample_phase_ < kCyclesPerSample && loader_ <= Loader::Byte && clear_left_ >= -kClearCycles &&
             clear_left_ <= kClearCycles && cycle_ < kStateMaxClock);
}

} // namespace offroad::snes
