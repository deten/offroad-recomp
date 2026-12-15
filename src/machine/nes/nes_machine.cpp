#include "machine/nes/nes_machine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace offroad::nes {

namespace {

constexpr std::uint32_t kStateVersion = 1;

// The picture chip makes no RGB: it sends a TV signal, which for a colour is a square wave
// between two levels at one of twelve phases. This takes each colour's wave apart the way a
// TV does: its average is the brightness, its part in step with the colour burst the colour.
std::array<std::uint32_t, 512> make_palette() {
    // Levels measured on the chip, in volts over the sync level.
    constexpr double kLow[4] = {0.350, 0.518, 0.962, 1.550}, kHigh[4] = {1.094, 1.506, 1.962, 1.962};
    constexpr double kBlack = 0.518, kWhite = 1.962, kDim = 0.746, kPi = 3.14159265358979323846;
    constexpr double kSaturation = 0.72, kTint = 8;  // degrees: as a TV is usually set
    std::array<std::uint32_t, 512> out{};
    for (int i = 0; i < 512; ++i) {
        const int hue = i & 15, level = hue > 13 ? 1 : i >> 4 & 3, emphasis = i >> 6;
        double y = 0, u = 0, v = 0;
        for (int p = 0; p < 12; ++p) {
            auto phase = [&](int c) { return (c + p) % 12 < 6; };
            const double lo = hue == 0 ? kHigh[level] : kLow[level], hi = hue > 12 ? kLow[level] : kHigh[level];
            double s = phase(hue) ? hi : lo;
            if (((emphasis & 1) && phase(0)) || ((emphasis & 2) && phase(4)) || ((emphasis & 4) && phase(8))) s *= kDim;
            s = (s - kBlack) / (kWhite - kBlack);
            const double a = (kTint - 30 * p) * kPi / 180;  // the burst is colour 8
            y += s / 12;
            u += s * std::cos(a) / 6;
            v += s * std::sin(a) / 6;
        }
        u *= kSaturation;
        v *= kSaturation;
        auto byte = [](double c) { return std::uint32_t(std::lround(std::clamp(c, 0.0, 1.0) * 255)); };
        out[std::size_t(i)] = byte(y + 1.140 * v) << 16 | byte(y - 0.395 * u - 0.581 * v) << 8 | byte(y + 2.032 * u);
    }
    return out;
}

} // namespace

const std::array<std::uint32_t, 512>& palette_rgb() {
    static const auto table = make_palette();
    return table;
}

NesMachine::NesMachine(Cartridge cart) {
    title_ = cart.name.empty() ? cart.source : cart.name;
    sha1_ = cart.sha1;
    nes_ = std::make_unique<Nes>(std::move(cart));
    fb_.width = kScreenWidth;
    fb_.height = kScreenHeight;
    fb_.direct = true;
    fb_.pixel_aspect = 8.0f / 7.0f;
    fb_.xrgb.assign(std::size_t(kScreenWidth) * kScreenHeight, 0);
}

std::uint8_t NesMachine::pad_bits(const PlayerInput& p, bool coin) {
    std::uint8_t b = 0;
    if (p.pedal >= 128 || p.nitro) b |= 0x01;  // A
    if (p.nitro) b |= 0x02;                    // B
    if (coin) b |= 0x08;                       // Start
    if (p.vertical < 0) b |= 0x10;
    if (p.vertical > 0) b |= 0x20;
    if (p.steer < 0) b |= 0x40;
    if (p.steer > 0) b |= 0x80;
    return b;
}

void NesMachine::run_frame(const MachineInputs& in) {
    for (int i = 0; i < 3; ++i) nes_->set_pad(i, pad_bits(in.player[i], in.coin[i]));
    nes_->run_frame();
    update_frame();
    start_pressed_ = in.coin[0] || in.coin[1] || in.coin[2] ? 60 : std::max(0, start_pressed_ - 1);
    choosing_ = nes_->ram()[ram::kChoosing] != 0 && nes_->ram()[ram::kPlaying] == 0 && (choosing_ || start_pressed_ > 0);
}

void NesMachine::update_frame() {
    const auto& f = nes_->ppu().frame();
    const auto& rgb = palette_rgb();
    for (std::size_t i = 0; i < f.size(); ++i) fb_.xrgb[i] = rgb[f[i]];
}

void NesMachine::drain_audio(std::vector<float>& out) {
    const std::size_t from = out.size();
    nes_->drain_audio(out);
    // The console's loudest mix is far above what its games use; this brings the version up
    // to the others.
    constexpr float kGain = 2.7f;
    for (std::size_t i = from; i < out.size(); ++i) out[i] = std::clamp(out[i] * kGain, -1.0f, 1.0f);
}

bool NesMachine::save_state(std::vector<std::uint8_t>& out) {
    StateIO s = StateIO::saver();
    std::uint32_t magic = state_tag("NEST"), version = kStateVersion;
    std::string id = sha1_;
    id.resize(40, ' ');
    s.io(magic, version);
    s.bytes(id.data(), 40);
    nes_->serialize(s);
    out = std::move(s.buffer());
    return true;
}

bool NesMachine::load_state(const std::uint8_t* data, std::size_t size) {
    StateIO s = StateIO::loader(data, size);
    std::uint32_t magic = 0, version = 0;
    char id[40] = {};
    s.io(magic, version);
    s.bytes(id, 40);
    std::string want = sha1_;
    want.resize(40, ' ');
    if (!s.ok() || magic != state_tag("NEST") || version != kStateVersion || std::memcmp(id, want.data(), 40) != 0)
        return false;

    std::vector<std::uint8_t> undo;
    save_state(undo);
    nes_->serialize(s);
    const bool ok = s.ok() && s.position() == size;
    if (!ok) {
        StateIO back = StateIO::loader(undo.data(), undo.size());
        back.io(magic, version);
        back.bytes(id, 40);
        nes_->serialize(back);
    }
    update_frame();
    return ok;
}

} // namespace offroad::nes
