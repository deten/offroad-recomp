#include "machine/snes/snes_machine.h"
#include "machine/snes/snes_marks.h"
#include "machine/snes/snes_ram.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

namespace offroad::snes {

namespace {
constexpr std::uint32_t kStateVersion = 1;
}

// Whether the cartridge's code uses the addresses in snes_ram.h, and where its race table is.
void SnesMachine::read_marks(const std::vector<std::uint8_t>& rom) {
    static constexpr struct { Place place; int at; } kPlaces[] = {
        {Place::Racers, ram::kRacers}, {Place::Track, ram::kTrack}, {Place::Race, ram::kRace}, {Place::Mode, ram::kMode},
        {Place::Reverse, ram::kReverse}, {Place::Lap, ram::kLap}, {Place::Players, ram::kPlayers},
        {Place::Money, ram::kMoney}, {Place::Nitro, ram::kNitro}, {Place::Order, ram::kOrder}, {Place::X, ram::kX},
        {Place::Y, ram::kY}, {Place::Speed, ram::kSpeed}, {Place::Clock, ram::kClock},
    };
    const auto at = find_marks(rom, kMarks, std::size(kMarks), int(Place::Count));
    auto found = [&](Place p) { return at[std::size_t(p)]; };
    const std::int64_t table = found(Place::RaceTable) < 0 ? -1 : lorom_offset(std::uint32_t(found(Place::RaceTable)), rom.size());
    if (table > 0 && std::size_t(table) + ram::kRaceTableSize <= rom.size()) race_table_ = std::size_t(table);
    map_known_ = race_table_ != 0 &&
                 std::all_of(std::begin(kPlaces), std::end(kPlaces), [&](const auto& p) { return found(p.place) == p.at; });
}

SnesMachine::SnesMachine(Cartridge cart) {
    title_ = cart.name.empty() ? cart.header.title : cart.name;
    sha1_ = cart.sha1;
    folder_ = cart.folder;
    checked_ = cart.checked;
    ranked_ = cart.ranked;
    read_marks(cart.rom);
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
    started_ = started_ || in.coin[0] || in.coin[1];
    snes_->run_frame();
    snes_->drain_audio(pcm_);
    update_frame();
}

void SnesMachine::trial_begin(int layout, bool reverse, bool autopilot) {
    trial_end();
    trial_ = Trial{};
    trial_.autopilot = autopilot;
    if (race_table_) {
        trial_.table_byte = snes_->rom()[race_table_];
        snes_->patch_rom(race_table_, std::uint8_t((layout & 0x0f) | (reverse ? 0x80 : 0)));
    }
    snes_->reset();
}

void SnesMachine::trial_end() {
    if (trial_.table_byte < 0) return;
    if (race_table_) snes_->patch_rom(race_table_, std::uint8_t(trial_.table_byte));
    trial_.table_byte = -1;
}

bool SnesMachine::trial_frame() {
    const auto& w = snes_->wram();
    std::uint16_t pad = 0;
    const int f = trial_.frame++;
    if (trial_.joined < 0) {
        // Start past the title, then Select for driver 1 to join, until it has.
        if (f % 120 < 6) pad = 0x1000;
        else if (f % 120 >= 60 && f % 120 < 66) pad = 0x2000;
    } else {
        static constexpr struct { int at, buttons; } kAfterJoin[] = {
            {100, 0x8000}, {140, 0x8000}, {180, 0x8000},  // B three times: a name of A A A
            {240, 0x0800},                                // Up: round to EXIT
            {300, 0x8000},                                // B: done
            {600, 0x0100}, {640, 0x0400}, {680, 0x0400},  // the Speed Shop: right, down, down
            {740, 0x8000},                                // B: on to the race
        };
        const int rel = f - trial_.joined;
        for (const auto& p : kAfterJoin)
            if (rel >= p.at && rel < p.at + 6) pad |= std::uint16_t(p.buttons);
    }
    snes_->set_pad(0, pad);
    snes_->set_pad(1, 0);
    snes_->run_frame();
    snes_->drain_audio(pcm_);
    update_frame();
    if (trial_.joined < 0 && w[ram::kPlayers] != 0) trial_.joined = f;
    if (trial_.joined < 0 || w[ram::kMode] != ram::kRacing) return false;
    trial_end();
    trial_park();
    return true;
}

void SnesMachine::trial_park() {
    snes_->poke_wram(ram::kRacers, trial_.autopilot ? 0x0e : 0x0f);
    const auto put16 = [&](int a, int v) {
        snes_->poke_wram(std::uint32_t(a), std::uint8_t(v));
        snes_->poke_wram(std::uint32_t(a + 1), std::uint8_t(v >> 8));
    };
    for (int d = 1; d < ram::kDrivers; ++d) {
        // Apart, so they don't push each other; at these X the sprite lands at screen X
        // 290-380 (measured on the USA dump, on every track: the view doesn't scroll).
        put16(ram::kX + 2 * d, 0x5800 + 0x800 * d);
        put16(ram::kY + 2 * d, 0x7700);
        put16(ram::kSpeed + 2 * d, 0);
    }
}

bool SnesMachine::truck_picture(int d, GhostLook& look, int& x, int& y) const {
    // Each driver's truck is one large sprite of tile 2d in palette d, and its shadow the
    // same tile in palette 4 (the game sorts the sprite table by height, so where they are
    // in it changes). The look is the shadow with the truck over it.
    const auto& oam = snes_->ppu().oam;
    int body = -1, shadow = -1;
    for (int i = 0; i < 128; ++i) {
        const std::uint8_t* e = &oam[std::size_t(i) * 4];
        const int hi = (oam[0x200 + std::size_t(i) / 4] >> ((i & 3) * 2)) & 3;
        if (e[2] != 2 * d || (e[3] & 1) || !(hi & 2) || e[1] >= kScreenHeight) continue;
        const int pal = (e[3] >> 1) & 7;
        if (pal == d && body < 0) body = i;
        else if (pal == 4 && shadow < 0) shadow = i;
    }
    if (body < 0) return false;
    struct Part { std::vector<std::uint32_t> px; int x, y, w, h; } parts[2];
    snes_->ppu().sprite_picture(body, parts[1].px, parts[1].x, parts[1].y, parts[1].w, parts[1].h);
    const int n = shadow >= 0 ? 2 : 1;
    if (shadow >= 0) snes_->ppu().sprite_picture(shadow, parts[0].px, parts[0].x, parts[0].y, parts[0].w, parts[0].h);
    const Part* drawn[2] = {shadow >= 0 ? &parts[0] : &parts[1], &parts[1]};
    // The box around the pixels that show.
    int x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
    for (int k = 0; k < n; ++k) {
        const Part& p = *drawn[k];
        for (int yy = 0; yy < p.h; ++yy)
            for (int xx = 0; xx < p.w; ++xx)
                if (p.px[std::size_t(yy * p.w + xx)]) {
                    x0 = std::min(x0, p.x + xx);
                    y0 = std::min(y0, p.y + yy);
                    x1 = std::max(x1, p.x + xx);
                    y1 = std::max(y1, p.y + yy);
                }
    }
    if (x1 < x0) return false;
    look.w = x1 - x0 + 1;
    look.h = y1 - y0 + 1;
    look.argb.assign(std::size_t(look.w) * std::size_t(look.h), 0);
    for (int k = 0; k < n; ++k) {
        const Part& p = *drawn[k];
        for (int yy = 0; yy < p.h; ++yy)
            for (int xx = 0; xx < p.w; ++xx)
                if (const std::uint32_t c = p.px[std::size_t(yy * p.w + xx)])
                    look.argb[std::size_t((p.y + yy - y0) * look.w + (p.x + xx - x0))] = c;
    }
    x = x0;
    y = y0;
    return true;
}

int SnesMachine::race_for(int layout, bool reverse) const {
    const auto& rom = snes_->rom();
    if (race_table_ == 0) return -1;
    for (int i = 0; i < ram::kRaceTableSize; ++i) {
        const std::uint8_t e = rom[race_table_ + std::size_t(i)];
        if ((e & 0x0f) == layout && ((e & 0x80) != 0) == reverse) return i;
    }
    return -1;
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
