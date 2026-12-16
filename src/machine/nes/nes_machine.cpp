#include "machine/nes/nes_machine.h"
#include "machine/nes/nes_marks.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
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

// Whether the cartridge's code uses the addresses in nes_ram.h, and where its tables are.
void NesMachine::read_marks(const std::vector<std::uint8_t>& prg) {
    static constexpr struct { Place place; int at; } kPlaces[] = {
        {Place::Order, ram::kOrder}, {Place::X, ram::kX}, {Place::Y, ram::kY}, {Place::Speed, ram::kSpeed},
        {Place::Knock, ram::kKnock}, {Place::Contact, ram::kContact}, {Place::Truck, ram::kTruck},
        {Place::Nitro, ram::kNitro}, {Place::Lap, ram::kLap}, {Place::Checkpoint, ram::kCheckpoint},
        {Place::Airborne, ram::kAirborne}, {Place::Choosing, ram::kChoosing}, {Place::Track, ram::kTrack},
        {Place::Clock, ram::kClock}, {Place::Players, ram::kPlayers}, {Place::Out, ram::kOut},
        {Place::Playing, ram::kPlaying}, {Place::Race, ram::kRace},
    };
    const auto at = find_marks(prg, kMarks, std::size(kMarks), int(Place::Count));
    auto found = [&](Place p) { return at[std::size_t(p)]; };
    known_sound_ = found(Place::Effect) == ram::kEffect;
    map_known_ = std::all_of(std::begin(kPlaces), std::end(kPlaces), [&](const auto& p) { return found(p.place) == p.at; });
    // Both tables are in the last bank. The screens' addresses: the code that picks one reads
    // the word at `Screens` + x, x from 2: the menus', a race's, one for drawing, the pause's.
    const std::size_t bank = prg.size() - 0x8000;
    const int list = found(Place::Screens), races = found(Place::RaceTable);
    if (list >= 0x8000 && list < 0xfff0 && races >= 0x8000 && races + ram::kRaceTableSize <= 0x10000) {
        auto word = [&](int n) {
            const std::size_t a = bank + std::size_t(list - 0x8000 + 2 * n);
            return std::uint16_t(prg[a] | prg[a + 1] << 8);
        };
        screens_ = {word(2), word(4), word(1)};
        race_table_ = bank + std::size_t(races - 0x8000);
    } else {
        map_known_ = false;
    }
}

NesMachine::NesMachine(Cartridge cart) {
    title_ = cart.name.empty() ? cart.source : cart.name;
    sha1_ = cart.sha1;
    folder_ = cart.folder;
    checked_ = cart.checked;
    ranked_ = cart.ranked;
    read_marks(cart.prg);
    nes_ = std::make_unique<Nes>(std::move(cart));
    // The sound program leaves a channel's registers alone while an effect has it: the byte
    // that says so tells effects from music.
    if (known_sound_) nes_->set_effects_at(ram::kEffect);
    fb_.width = kScreenWidth;
    fb_.height = kScreenHeight;
    fb_.direct = true;
    fb_.pixel_aspect = 8.0f / 7.0f;
    fb_.xrgb.assign(std::size_t(kScreenWidth) * kScreenHeight, 0);
    save_state(power_on_);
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
    for (int i = 0; i < players(); ++i) nes_->set_pad(i, trial_.racing && i > 0 ? 0 : pad_bits(in.player[i], in.coin[i]));
    nes_->run_frame();
    if (trial_.racing) trial_park();
    update_frame();
    const bool start = std::any_of(std::begin(in.coin), std::end(in.coin), [](bool c) { return c; });
    started_ = started_ || start;
    start_pressed_ = start ? 60 : std::max(0, start_pressed_ - 1);
    choosing_ = nes_->ram()[ram::kChoosing] != 0 && nes_->ram()[ram::kPlaying] == 0 && (choosing_ || start_pressed_ > 0);
}

bool NesMachine::trial_known() const {
    const auto& rom = nes_->prg();
    if (!map_known_) return false;
    return std::all_of(rom.begin() + std::ptrdiff_t(race_table_), rom.begin() + std::ptrdiff_t(race_table_) + ram::kRaceTableSize,
                       [](std::uint8_t b) { return b < 2 * kTrackCount; });
}

void NesMachine::trial_list_back() {
    if (trial_.list_byte >= 0) nes_->patch_prg(race_table_, std::uint8_t(trial_.list_byte));
    trial_.list_byte = -1;
}

void NesMachine::trial_begin(int layout, bool reverse, bool autopilot) {
    trial_reset();
    trial_.autopilot = autopilot;
    trial_.list_byte = nes_->prg()[race_table_];
    nes_->patch_prg(race_table_, std::uint8_t((layout & 7) | (reverse ? 8 : 0)));
}

void NesMachine::trial_reset() {
    trial_list_back();
    trial_ = Trial{};
    choosing_ = started_ = false;
    start_pressed_ = 0;
    load_state(power_on_.data(), power_on_.size());
}

bool NesMachine::trial_frame() {
    // Start at the title, Start for one player, then A and the D-pad through the choice of
    // name and country and out of the shop; the race is up at about frame 2,550.
    static constexpr struct { int at, frames, buttons; } kPresses[] = {
        {500, 6, 0x08}, {620, 6, 0x08}, {780, 10, 0x01}, {850, 120, 0x20}, {1000, 10, 0x01}, {1200, 10, 0x01},
        {1350, 10, 0x01}, {1500, 120, 0x20}, {1640, 40, 0x80}, {1700, 10, 0x01}, {1900, 10, 0x01}, {2100, 10, 0x01},
    };
    const int f = ++trial_.frame;
    std::uint8_t pad = 0;
    for (const auto& p : kPresses)
        if (f >= p.at && f < p.at + p.frames) pad |= std::uint8_t(p.buttons);
    for (int i = 0; i < players(); ++i) nes_->set_pad(i, i == 0 && !trial_.racing ? pad : 0);
    nes_->run_frame();
    update_frame();
    const auto& m = nes_->ram();
    if (trial_.racing) {  // a frame later: the picture without the others
        trial_park();
        return true;
    }
    if (m[ram::kPlaying] && (m[ram::kScreen] | m[ram::kScreen + 1] << 8) == screens_.race) {
        trial_list_back();
        trial_.racing = true;
        trial_park();
    }
    return false;
}

void NesMachine::trial_park() {
    nes_->poke_ram(ram::kPlayers, ram::kTrucks);
    if (trial_.autopilot) nes_->poke_ram(ram::kOut, 1);
    for (int d = 1; d < ram::kTrucks; ++d) {
        nes_->poke_ram(ram::kX + d, std::uint8_t(80 * d - 40));  // apart, so they don't push each other
        nes_->poke_ram(ram::kY + d, 0);
        nes_->poke_ram(ram::kSpeed + d, 0);
    }
}

bool NesMachine::truck_picture(int d, GhostLook& look, int& x, int& y) const {
    // Truck d is up to four sprites, tiles 10 + 4d on, in palette d.
    const Ppu& ppu = nes_->ppu();
    const auto& rgb = palette_rgb();
    int at[64], n = 0, x0 = 256, y0 = 256, x1 = -1, y1 = -1;
    for (int i = 0; i < 64; ++i) {
        const std::uint8_t* s = &ppu.oam[std::size_t(i) * 4];
        if (s[0] >= 239 || s[1] < 10 + 4 * d || s[1] > 13 + 4 * d || (s[2] & 3) != d) continue;
        at[n++] = i;
        x0 = std::min<int>(x0, s[3]);
        y0 = std::min<int>(y0, s[0] + 1);
        x1 = std::max<int>(x1, s[3] + 7);
        y1 = std::max<int>(y1, s[0] + 8);
    }
    if (n == 0 || x1 - x0 > 40 || y1 - y0 > 40) return false;
    look.w = x1 - x0 + 1;
    look.h = y1 - y0 + 1;
    look.argb.assign(std::size_t(look.w) * std::size_t(look.h), 0);
    while (n-- > 0) {  // the first in the table is in front
        const std::uint8_t* s = &ppu.oam[std::size_t(at[n]) * 4];
        std::uint16_t px[64];
        ppu.sprite_pixels(at[n], px);
        for (int i = 0; i < 64; ++i)
            if (px[i]) look.argb[std::size_t((s[0] + 1 - y0 + i / 8) * look.w + s[3] - x0 + i % 8)] = 0xff000000u | rgb[px[i] & 511];
    }
    x = x0;
    y = y0;
    return true;
}

void NesMachine::update_frame() {
    const auto& f = nes_->ppu().frame();
    const auto& rgb = palette_rgb();
    for (std::size_t i = 0; i < f.size(); ++i) fb_.xrgb[i] = rgb[f[i]];
    fb_.pixel_tiles = nes_->ppu().tiles_frame();
}

void NesMachine::record_tiles(bool on) { nes_->record_tiles(on ? &palette_rgb() : nullptr); }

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
