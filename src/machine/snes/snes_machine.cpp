#include "machine/snes/snes_machine.h"

#include <cstring>
#include <utility>

namespace offroad::snes {

namespace {
constexpr std::uint32_t kStateVersion = 1;
}

SnesMachine::SnesMachine(Cartridge cart) {
    title_ = cart.name.empty() ? cart.header.title : cart.name;
    sha1_ = cart.sha1;
    snes_ = std::make_unique<Snes>(std::move(cart));
    fb_.width = kScreenWidth;
    fb_.height = kScreenHeight;
    fb_.direct = true;
    fb_.pixel_aspect = 8.0f / 7.0f;
    fb_.xrgb.assign(std::size_t(kScreenWidth) * kScreenHeight, 0);
}

std::uint16_t SnesMachine::pad_bits(const PlayerInput& p, bool coin) {
    std::uint16_t b = 0;
    if (p.pedal >= 128 || p.nitro) b |= 0x8000;  // B
    if (p.nitro) b |= 0x4000;                    // Y
    if (coin) b |= 0x3000;                       // Select, Start
    if (p.vertical < 0) b |= 0x0800;
    if (p.vertical > 0) b |= 0x0400;
    if (p.steer < 0) b |= 0x0200;
    if (p.steer > 0) b |= 0x0100;
    return b;
}

void SnesMachine::run_frame(const MachineInputs& in) {
    for (int port = 0; port < 2; ++port) snes_->set_pad(port, pad_bits(in.player[port], in.coin[port]));
    snes_->run_frame();
    snes_->drain_audio(pcm_);
    update_frame();
}

void SnesMachine::update_frame() {
    const auto& f = snes_->ppu().frame();
    std::memcpy(fb_.xrgb.data(), f.data(), f.size() * sizeof(std::uint32_t));
    fb_.pixel_tiles = snes_->ppu().record_tiles ? snes_->ppu().tiles_frame() : nullptr;
}

void SnesMachine::drain_audio(std::vector<float>& out) {
    // Output sample k sits at phase_/3 input samples after last_; each step is 2/3 of one.
    const std::size_t n = pcm_.size() / 2;
    auto at = [&](std::size_t i, int ch) -> int {  // i = 0 is last_, i = 1.. the new samples
        return i == 0 ? last_[ch] : pcm_[(i - 1) * 2 + std::size_t(ch)];
    };
    for (;;) {
        const std::size_t i = std::size_t(phase_ / 3);
        if (i + 1 > n) break;
        const int f = phase_ % 3;
        for (int ch = 0; ch < 2; ++ch) {
            const int a = at(i, ch), b = at(i + 1, ch);
            out.push_back(float(a * 3 + (b - a) * f) / (3.0f * 32768.0f));
        }
        phase_ += 2;
    }
    if (n > 0) {
        last_[0] = pcm_[(n - 1) * 2];
        last_[1] = pcm_[(n - 1) * 2 + 1];
        phase_ -= int(n) * 3;
    }
    pcm_.clear();
}

bool SnesMachine::save_state(std::vector<std::uint8_t>& out) {
    StateIO s = StateIO::saver();
    std::uint32_t magic = state_tag("SNST"), version = kStateVersion;
    std::string id = sha1_;
    id.resize(40, ' ');
    s.io(magic, version);
    s.bytes(id.data(), 40);
    snes_->serialize(s);
    out = std::move(s.buffer());
    return true;
}

bool SnesMachine::load_state(const std::uint8_t* data, std::size_t size) {
    StateIO check = StateIO::loader(data, size);
    std::uint32_t magic = 0, version = 0;
    char id[40] = {};
    check.io(magic, version);
    check.bytes(id, 40);
    std::string want = sha1_;
    want.resize(40, ' ');
    if (!check.ok() || magic != state_tag("SNST") || version != kStateVersion || std::memcmp(id, want.data(), 40) != 0)
        return false;

    std::vector<std::uint8_t> undo;
    save_state(undo);
    StateIO s = StateIO::loader(data, size);
    s.io(magic, version);
    s.bytes(id, 40);
    snes_->serialize(s);
    if (!s.ok() || s.position() != size) {
        StateIO back = StateIO::loader(undo.data(), undo.size());
        back.io(magic, version);
        back.bytes(id, 40);
        snes_->serialize(back);
        update_frame();
        return false;
    }
    update_frame();
    return true;
}

} // namespace offroad::snes
