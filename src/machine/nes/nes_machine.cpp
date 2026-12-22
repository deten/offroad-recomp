#include "machine/nes/nes_machine.h"
#include "machine/nes/nes_marks.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

namespace offroad::nes {

namespace {

constexpr std::uint32_t kStateVersion = 2;  // 2: which channels play an effect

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
    // The direction table, also in the last bank, from the code that reads it (3:DF99 on the
    // USA cartridge): LDA facing,X; LSR x3; TAY; LDA table,Y; CLC; ADC #$C0; AND #$F8.
    static constexpr int kRead[] = {0xb5, ram::kFacing, 0x4a, 0x4a, 0x4a, 0xa8, 0xb9, -1, -1, 0x18, 0x69, 0xc0, 0x29, 0xf8};
    for (std::size_t a = bank; a + std::size(kRead) <= prg.size(); ++a) {
        if (!std::equal(std::begin(kRead), std::end(kRead), prg.begin() + std::ptrdiff_t(a), [](int k, std::uint8_t b) { return k < 0 || k == b; })) continue;
        const int table = prg[a + 7] | prg[a + 8] << 8;
        if (table >= 0x8000 && table + 32 <= 0x10000) directions_ = bank + std::size_t(table - 0x8000);
        break;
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
    // HD scenes' pens: under 64 the scene shows (the colour without emphasis, for its
    // brightness); 64 on, the game's own colour (emphasis << 6 | colour), kept in front.
    for (std::size_t i = 0; i < 64; ++i) fb_.palette[i] = palette_rgb()[i];
    for (std::size_t i = 0; i < 512; ++i) fb_.palette[64 + i] = palette_rgb()[i];
    save_state(power_on_);
}

std::uint8_t NesMachine::pad_bits(const PlayerInput& p, bool coin, bool racing) {
    std::uint8_t b = 0;
    if (p.pedal >= 128 || (p.nitro && !racing)) b |= 0x01;  // A
    if (p.nitro) b |= 0x02;                    // B
    if (coin) b |= 0x08;                       // Start
    if (p.vertical < 0) b |= 0x10;
    if (p.vertical > 0) b |= 0x20;
    if (p.steer < 0) b |= 0x40;
    if (p.steer > 0) b |= 0x80;
    return b;
}

void NesMachine::run_frame(const MachineInputs& in) {
    const auto& m = nes_->ram();
    const bool race = map_known_ && m[ram::kPlaying] != 0 && (m[ram::kScreen] | m[ram::kScreen + 1] << 8) == screens_.race;
    for (int i = 0; i < players(); ++i) nes_->set_pad(i, trial_.racing && i > 0 ? 0 : pad_bits(in.player[i], in.coin[i], race));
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
    const auto& m = nes_->ram();
    const int screen = m[ram::kScreen] | m[ram::kScreen + 1] << 8;
    if (recording_ && map_known_ && directions_ && m[ram::kPlaying] && (screen == screens_.race || screen == screens_.paused)) {
        fill_scene();
    } else {
        fb_.has_sprites = false;
        fb_.scene = 0;
        for (Seen& s : seen_) s.frames = 0;
    }
}

namespace {

// What a race's sprite that isn't a truck is, by its tile, in the arcade's pictures, which HD
// scenes know: a nitro, a bag of money, dust and the smoke of a nitro. 0: something to keep as
// the game draws it, as the numbers over the trucks; -1: nothing to show, as the shadows (the 3D
// trucks have their own) and the starter (he is in the scene). The last wisps of a cloud, a
// few dots each, go too: the soft clouds have faded by then.
int arcade_picture(int tile) {
    if (tile == 209) return 0x44f7;
    if (tile == 210) return 0x4007;
    if (tile >= 211 && tile <= 215) return 0x4177 + (tile - 211) * 16;
    if (tile == 182 || tile == 183 || (tile >= 219 && tile <= 228)) return 0x41e7 + (tile % 8) * 16;
    if (tile == 81 || (tile >= 192 && tile <= 199) || (tile >= 216 && tile <= 218) || (tile >= 229 && tile <= 233)) return -1;
    return 0;
}

} // namespace

// For HD scenes: the track that is up, its trucks as the physics holds them, and which pixels
// are the game's own to keep in front: the lap boards along the top, and every sprite that
// isn't a truck. The trucks on the screen are drawn from where the last frame left them.
void NesMachine::fill_scene() {
    const auto& m = nes_->ram();
    const Ppu& ppu = nes_->ppu();
    const auto& f = ppu.frame();
    constexpr int kW = kScreenWidth, kH = kScreenHeight;
    fb_.scene = kSceneView + std::uint64_t(m[ram::kTrack] & 7);
    fb_.has_sprites = true;
    fb_.sprite_age = 0;
    fb_.sprite_period = 1;
    fb_.sprites.clear();
    fb_.sprite_at.assign(std::size_t(kW) * kH, 0);
    for (int i = 0; i < kW * kH; ++i) fb_.pens[std::size_t(i)] = std::uint16_t(i < kSceneTop * kW ? 64 + f[std::size_t(i)] : f[std::size_t(i)] & 63);

    int truck_at[ram::kTrucks];  // in fb_.sprites, or -1
    for (int d = 0; d < ram::kTrucks; ++d) {
        Seen& s = seen_[std::size_t(d)];
        truck_at[d] = -1;
        if (s.frames == 0 || s.y == 0) continue;  // not drawn
        FrameSprite t;
        t.truck = t.posed = true;
        t.flags = std::uint8_t(d << 4);
        t.depth = std::uint8_t(s.y);
        t.x = std::int16_t(s.x);
        t.y = std::int16_t(s.y - s.h);
        t.left = std::int16_t(s.x - 8);
        t.top = std::int16_t(s.y - s.h);
        t.width = t.height = 16;
        // Track space: x along the screen, y up it (so 256 - the game's y, and a unit on, where
        // the middle of the truck the sprites show stands), h up.
        const int a = (prg()[directions_ + std::size_t((s.facing >> 3) & 31)] + 0xc0) & 0xf8;
        t.pose.x = std::int16_t(s.x * 32);
        t.pose.y = std::int16_t((257 - s.y) * 32);
        t.pose.h = std::int16_t(s.h * 32);
        t.pose.ground = std::int16_t(s.ground * 32);
        t.pose.facing = std::uint16_t(a * 256 + 32768);  // the game's angle runs the other way, from -x
        t.pose.pitch = std::int16_t(std::lround(s.pitch * (65536.0f / 6.2831853f)));
        truck_at[d] = int(fb_.sprites.size());
        fb_.sprites.push_back(t);
    }
    // Each pixel a sprite shows: the first in the table that has it is in front.
    std::vector<std::uint8_t> done(std::size_t(kW) * kH, 0);
    std::vector<std::pair<int, int>> body;  // the trucks' pixels: in fb_.sprites, on the screen
    std::vector<std::uint8_t> masked(std::size_t(kW) * kH, 0);
    for (int i = 0; i < 64; ++i) {
        const std::uint8_t* o = &ppu.oam[std::size_t(i) * 4];
        if (o[0] >= 239) continue;
        std::uint16_t px[64];
        ppu.sprite_pixels(i, px);
        const int d = o[2] & 3;
        const bool truck = o[1] >= 10 + 4 * d && o[1] <= 14 + 4 * d && truck_at[d] >= 0;
        // Behind the background: the pieces that hide a truck where a wall stands in front of it.
        const bool mask = !truck && (o[2] & 0x20);
        const int picture = truck || mask || o[0] + 1 < kSceneTop ? 0 : arcade_picture(o[1]);
        int owner = truck ? truck_at[d] + 1 : 0;
        if (picture > 0) {
            FrameSprite t;
            t.id = std::uint16_t(picture);
            t.flags = picture == 0x44f7 || picture == 0x4007 ? 0x0a : 0;
            t.x = t.left = std::int16_t(o[3]);
            t.top = std::int16_t(o[0] + 1);
            t.width = t.height = 8;
            t.y = std::int16_t(o[0] + 9);
            t.depth = std::uint8_t(std::min(o[0] + 9, 255));
            fb_.sprites.push_back(t);
            owner = int(fb_.sprites.size());
        }
        for (int k = 0; k < 64; ++k) {
            const int x = o[3] + k % 8, y = o[0] + 1 + k / 8;
            if (!px[k] || x >= kW || y >= kH) continue;
            const std::size_t at = std::size_t(y) * kW + std::size_t(x);
            if (mask) masked[at] = 1;
            if (truck && y >= kSceneTop) body.emplace_back(truck_at[d], int(at));
            if (done[at] || f[at] != (px[k] & 0x7fff)) continue;
            done[at] = 1;
            if (owner) fb_.sprite_at[at] = std::uint8_t(owner);
            if (!truck && !mask && picture >= 0) fb_.pens[at] = std::uint16_t(64 + f[at]);
        }
    }
    // What of each truck the game shows, and what it hides behind the background. Not the pieces
    // that are missing because a line has room for eight sprites only.
    for (const auto& [i, at] : body) {
        FrameSprite& t = fb_.sprites[std::size_t(i)];
        const int x = at % kW - t.left + 4, y = at / kW - t.top + 4;
        if (x < 0 || y < 0 || x >= 24 || y >= 24) continue;
        if (fb_.sprite_at[std::size_t(at)] == i + 1) t.shown[std::size_t(y)] |= 1u << x;
        else if (masked[std::size_t(at)] && !done[std::size_t(at)]) t.hidden[std::size_t(y)] |= 1u << x;
    }
    // Where it hides some, also what it would hide around it: a model is larger than the sprites.
    for (FrameSprite& t : fb_.sprites) {
        if (!t.truck || std::all_of(t.hidden.begin(), t.hidden.end(), [](std::uint32_t row) { return row == 0; })) continue;
        for (int y = std::max(t.top - 4, kSceneTop); y < std::min(t.top + 20, kH); ++y)
            for (int x = std::max(t.left - 4, 0); x < std::min(t.left + 20, kW); ++x) {
                const std::size_t at = std::size_t(y) * kW + std::size_t(x);
                if (masked[at] && !done[at]) t.hidden[std::size_t(y - t.top + 4)] |= 1u << (x - t.left + 4);
            }
    }
    // What the next frame's sprites will be drawn from.
    for (int d = 0; d < ram::kTrucks; ++d) {
        Seen& s = seen_[std::size_t(d)];
        const int x = m[std::size_t(ram::kX + d)], y = m[std::size_t(ram::kY + d)], h = m[std::size_t(ram::kHeight + d)];
        if (s.frames > 0) {
            // Nose up or down as the truck climbs or falls along its way, over four frames.
            const int b = s.frames % 4;
            const float run = std::hypot(float(x - s.back_x[b]), float(y - s.back_y[b]));
            const float aim = s.frames >= 4 && run > 1.5f ? std::clamp(std::atan2(float(h - s.back_h[b]), run), -0.5f, 0.5f) : 0.0f;
            s.pitch += (aim - s.pitch) * (run > 1.5f ? 0.5f : 0.2f);
        } else {
            s.pitch = 0;
        }
        s.back_x[s.frames % 4] = x;
        s.back_y[s.frames % 4] = y;
        s.back_h[s.frames % 4] = h;
        s.x = x;
        s.y = y;
        s.h = h;
        s.ground = m[std::size_t(ram::kGround + d)];
        s.facing = m[std::size_t(ram::kFacing + d)];
        ++s.frames;
    }
}

std::array<int, 3> NesMachine::coming_tracks() const {
    std::array<int, 3> t{-1, -1, -1};
    if (!map_known_) return t;
    const auto& m = nes_->ram();
    const int race = m[ram::kRace];  // from 1: the list's entry `race` is the next one's
    t[0] = m[ram::kTrack] & 7;
    for (int k = 1; k < 3; ++k) {
        const int i = race + k - 1;
        if (i >= 0 && i < ram::kRaceTableSize) t[std::size_t(k)] = prg()[race_table_ + std::size_t(i)] & 7;
    }
    return t;
}

void NesMachine::record_tiles(bool on) {
    recording_ = on;
    nes_->record_tiles(on ? &palette_rgb() : nullptr);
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
    nes_->serialize_effects(s);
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
    if (!s.ok() || magic != state_tag("NEST") || version < 1 || version > kStateVersion || std::memcmp(id, want.data(), 40) != 0)
        return false;

    std::vector<std::uint8_t> undo;
    save_state(undo);
    nes_->serialize(s);
    if (version >= 2) nes_->serialize_effects(s);
    const bool ok = s.ok() && s.position() == size;
    if (!ok) {
        StateIO back = StateIO::loader(undo.data(), undo.size());
        back.io(magic, version);
        back.bytes(id, 40);
        nes_->serialize(back);
        nes_->serialize_effects(back);
    } else {
        std::vector<float> stale;  // sound from before the load
        nes_->drain_audio(stale);
    }
    update_frame();
    return ok;
}

} // namespace offroad::nes
