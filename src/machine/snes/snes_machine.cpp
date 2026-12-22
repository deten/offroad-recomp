#include "machine/snes/snes_machine.h"
#include "machine/snes/snes_marks.h"
#include "machine/snes/snes_ram.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

namespace offroad::snes {

namespace {
constexpr std::uint32_t kStateVersion = 2;  // 2: where the sound's change to 48 kHz is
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
    // The routine that makes the game's random numbers: its five bytes are found by its code,
    // the same in all three cartridges.
    static constexpr std::uint8_t kRandom[] = {0x66, 0x51, 0xa5, 0x50, 0x48, 0x6a, 0x85, 0x51, 0xa5, 0x4f, 0xaa};
    random_known_ = std::search(rom.begin(), rom.end(), std::begin(kRandom), std::end(kRandom)) != rom.end();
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
    wake_random();
    fb_.width = kScreenWidth;
    fb_.height = kScreenHeight;
    fb_.direct = true;
    fb_.pixel_aspect = 8.0f / 7.0f;
    fb_.xrgb.assign(std::size_t(kScreenWidth) * kScreenHeight, 0);
}

// Each random number is worked out from the last few, so from all zeros they stay zero: the
// computer's trucks then never use a nitro or get faster. The game never sets them, and counts
// on what a console's memory happens to hold when it is switched on; here that is all zeros.
void SnesMachine::wake_random() {
    if (!random_known_ || in_trial_) return;
    const auto& w = snes_->wram();
    if (w[ram::kRandom] | w[ram::kRandom + 1] | w[ram::kRandom + 2] | w[ram::kRandom + 3] | (w[ram::kRandom + 4] & 1)) return;
    for (int i = 0; i < ram::kRandomBytes; ++i) snes_->poke_wram(std::uint32_t(ram::kRandom + i), 0x55);
}

bool SnesMachine::racing() const {
    const auto& w = snes_->wram();
    return map_known_ && w[ram::kPlayers] != 0 && w[ram::kMode] == ram::kRacing;
}

std::uint16_t SnesMachine::pad_bits(const PlayerInput& p, bool coin, bool racing) {
    std::uint16_t b = 0;
    if (p.pedal >= 128 || (p.nitro && !racing)) b |= 0x8000;  // B
    if (p.nitro) b |= 0x4000;                    // Y
    if (coin) b |= 0x3000;                       // Select, Start
    if (p.vertical < 0) b |= 0x0800;
    if (p.vertical > 0) b |= 0x0400;
    if (p.steer < 0) b |= 0x0200;
    if (p.steer > 0) b |= 0x0100;
    return b;
}

void SnesMachine::run_frame(const MachineInputs& in) {
    const bool race = racing();
    for (int port = 0; port < 2; ++port) snes_->set_pad(port, pad_bits(in.player[port], in.coin[port], race));
    started_ = started_ || in.coin[0] || in.coin[1];
    snes_->run_frame();
    snes_->drain_audio(pcm_);
    update_frame();
}

void SnesMachine::trial_begin(int layout, bool reverse, bool autopilot) {
    trial_end();
    trial_ = Trial{};
    trial_.autopilot = autopilot;
    // Every trial is the same race: no luck in it, as in the releases the best times come from.
    in_trial_ = true;
    if (random_known_)
        for (int i = 0; i < ram::kRandomBytes; ++i) snes_->poke_wram(std::uint32_t(ram::kRandom + i), 0);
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
    const auto& w = snes_->wram();
    if (recording_ && map_known_ && snes_->ppu().record_layers && w[ram::kMode] == ram::kRacing) {
        fill_scene();
    } else {
        fb_.has_sprites = false;
        fb_.scene = 0;
        for (Seen& s : seen_) s.frames = 0;
    }
}

// For HD scenes: the track that is up, its trucks as the physics holds them, and which pixels
// are the game's own to keep in front: the third background (the lap board, the track's name,
// the starter, the bars along the top and bottom), the backdrop (the black of the starter's
// circle) and every sprite that isn't a truck, its shadow, dust or a splash. The picture is drawn from the sprite table and the trucks as the last frame left
// them. The track's space is the arcade's: a unit is 32 of the game's, heights 64 lower.
void SnesMachine::fill_scene() {
    const auto& w = snes_->wram();
    const Ppu& ppu = snes_->ppu();
    const auto& layer = ppu.layers();
    constexpr int kW = kScreenWidth, kH = kScreenHeight;
    fb_.scene = kSceneView + std::uint64_t(w[ram::kTrack] & 15);
    const int bright = ppu.reg[0x00] & 0x80 ? 0 : ppu.reg[0x00] & 15;  // INIDISP: forced blank, brightness
    fb_.light = bright ? float(bright + 1) / 16.0f : 0.0f;
    fb_.has_sprites = true;
    fb_.sprite_age = 0;
    fb_.sprite_period = 1;
    fb_.sprites.clear();
    fb_.sprite_at.assign(std::size_t(kW) * kH, 0);

    int truck_at[ram::kDrivers];  // in fb_.sprites, or -1
    // Drivers red, blue, yellow, grey; the scenes' teams are red, yellow, blue, grey.
    static constexpr std::uint8_t kTeam[ram::kDrivers] = {0, 2, 1, 3};
    for (int d = 0; d < ram::kDrivers; ++d) {
        const Seen& s = seen_[std::size_t(d)];
        truck_at[d] = -1;
        if (s.frames == 0) continue;
        FrameSprite t;
        t.truck = t.posed = true;
        t.flags = std::uint8_t(kTeam[d] << 4);
        t.depth = std::uint8_t(std::clamp(s.top + 16, 0, 255));
        t.left = std::int16_t(s.left);
        t.top = std::int16_t(s.top);
        t.x = std::int16_t(s.left + 8);
        t.y = std::int16_t(s.top + 8);
        t.width = t.height = 16;
        t.pose.x = std::int16_t(s.x);
        t.pose.y = std::int16_t(s.y);
        t.pose.h = std::int16_t((s.h - 64) * 32);
        t.pose.ground = std::int16_t((s.ground - 64) * 32);
        t.pose.facing = std::uint16_t(s.facing << 8);
        t.pose.pitch = std::int16_t(std::lround(s.pitch * (65536.0f / 6.2831853f)));
        t.pose.roll = std::int16_t(std::lround(s.roll * (65536.0f / 6.2831853f)));
        truck_at[d] = int(fb_.sprites.size());
        fb_.sprites.push_back(t);
    }

    // The game's own pixels get pens from 64 up, a colour each; the scene's stay below.
    inks_.clear();
    int next_pen = 64;
    auto ink = [&](std::size_t i) {
        const std::uint32_t c = fb_.xrgb[i];
        auto [it, added] = inks_.try_emplace(c, std::uint16_t(next_pen));
        if (added) {
            if (next_pen < int(fb_.palette.size())) {
                fb_.palette[std::size_t(next_pen)] = c;
                ++next_pen;
            } else {
                it->second = std::uint16_t(next_pen - 1);  // out of pens: the last colour
            }
        }
        fb_.pens[i] = it->second;
    };
    // Dust (palette 5) and splashes (6) are see-through, mixed with the track under them: the
    // scene draws its own in their place, as for the arcade's (FrameSprite ids of its pictures).
    std::array<std::int16_t, 128> puff_at;
    puff_at.fill(-1);
    for (std::size_t i = 0; i < std::size_t(kW) * kH; ++i) {
        const std::uint8_t l = layer[i];
        fb_.pens[i] = 0;
        if (l < 0x80) {
            if (l >= 2) ink(i);  // BG1 and BG2 are the scene's
            continue;
        }
        // A truck is a 16x16 sprite of tile 2d in palette d; its shadow the same in palette 4.
        const int slot = l & 0x7f;
        const std::uint8_t* o = &drawn_oam_[std::size_t(slot) * 4];
        const int tile = o[2] | (o[3] & 1) << 8, palette = o[3] >> 1 & 7;
        const int d = tile < 8 && !(tile & 1) && (palette == tile / 2 || palette == 4) ? tile / 2 : -1;
        if (d >= 0) {
            if (truck_at[d] >= 0) fb_.sprite_at[i] = std::uint8_t(truck_at[d] + 1);
            else if (palette != 4) ink(i);
            continue;
        }
        if (palette < 4) {
            ink(i);
            continue;
        }
        if (puff_at[std::size_t(slot)] < 0 && fb_.sprites.size() < 255) {
            const bool big = drawn_oam_[512 + std::size_t(slot) / 4] >> (2 * (slot % 4) + 1) & 1;
            const int x = o[0] | (drawn_oam_[512 + std::size_t(slot) / 4] >> (2 * (slot % 4)) & 1) << 8;
            FrameSprite p;
            p.id = std::uint16_t(palette == 6 ? 0x41d6 + (tile & 7) * 0x10 : 0x4177 + (tile % 6) * 0x10);
            p.left = std::int16_t(x >= 256 ? x - 512 : x);
            p.top = std::int16_t(o[1] + 1);
            p.width = p.height = std::int16_t(big ? 16 : 8);
            p.x = std::int16_t(p.left + p.width / 2);
            p.y = std::int16_t(p.top + p.height / 2);
            p.depth = std::uint8_t(std::clamp(p.top + p.height, 0, 255));
            puff_at[std::size_t(slot)] = std::int16_t(fb_.sprites.size());
            fb_.sprites.push_back(p);
        }
        if (puff_at[std::size_t(slot)] >= 0) fb_.sprite_at[i] = std::uint8_t(puff_at[std::size_t(slot)] + 1);
    }

    // What the next frame is drawn from.
    drawn_oam_ = ppu.oam;
    const auto word = [&](int a) { return int(w[std::size_t(a)] | w[std::size_t(a + 1)] << 8); };
    for (int d = 0; d < ram::kDrivers; ++d) {
        Seen& s = seen_[std::size_t(d)];
        s.x = word(ram::kX + 2 * d);
        s.y = word(ram::kY + 2 * d);
        s.h = w[std::size_t(ram::kHeight + d)];
        int ground = 0;
        for (int k = 0; k < 4; ++k) {
            s.wheel[k] = w[std::size_t(ram::kWheels + 4 * d + k)];
            ground += w[std::size_t(ram::kGroundUnder + 4 * d + k)];
        }
        s.ground = (ground + 2) / 4;
        s.facing = w[std::size_t(ram::kFacing + d)];
        s.left = std::int16_t(word(ram::kScreenX + 2 * d));
        s.top = w[std::size_t(ram::kScreenY + d)];
        // Nose up and left side down, from the wheels: they stand 254 of the game's units out
        // from the middle at 45 degrees, so 11.2 track units apart either way.
        constexpr float kSpan = 254.0f / 32.0f * 1.41421356f;
        const float pitch = std::atan2(float(s.wheel[2] + s.wheel[3] - s.wheel[0] - s.wheel[1]) * 0.5f, kSpan);
        const float roll = std::atan2(float(s.wheel[1] + s.wheel[3] - s.wheel[0] - s.wheel[2]) * 0.5f, kSpan);
        const float k = s.frames > 0 ? 0.5f : 1.0f;
        s.pitch += (std::clamp(pitch, -0.6f, 0.6f) - s.pitch) * k;
        s.roll += (std::clamp(roll, -0.6f, 0.6f) - s.roll) * k;
        ++s.frames;
    }
}

std::array<int, 3> SnesMachine::coming_tracks() const {
    std::array<int, 3> t{-1, -1, -1};
    if (!map_known_) return t;
    const auto& w = snes_->wram();
    const int race = w[ram::kRace];  // from 0: the list's entry `race` is this one's
    t[0] = w[ram::kTrack] & 15;
    for (int k = 1; k < 3; ++k) {
        const int i = race + k;
        if (i >= 0 && i < ram::kRaceTableSize) t[std::size_t(k)] = snes_->rom()[race_table_ + std::size_t(i)] & 15;
    }
    return t;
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

// The change to 48 kHz, as it is once the samples made so far are drained: whoever saves may
// drain them after, and a load drops those it finds.
void SnesMachine::serialize_resampler(StateIO& s) {
    const int n = int(pcm_.size() / 2);
    std::int16_t last[2] = {last_[0], last_[1]};
    if (n > 0) std::copy(pcm_.end() - 2, pcm_.end(), last);
    int phase = phase_ < n * 3 ? (n * 3 - phase_) & 1 : phase_ - n * 3;  // it steps by 2
    s.io(last, phase);
    s.check(phase >= 0 && phase < 3);
    if (!s.loading() || !s.ok() || !s.at_end()) return;
    std::copy(std::begin(last), std::end(last), last_);
    phase_ = phase;
}

bool SnesMachine::save_state(std::vector<std::uint8_t>& out) {
    StateIO s = StateIO::saver();
    std::uint32_t magic = state_tag("SNST"), version = kStateVersion;
    std::string id = sha1_;
    id.resize(40, ' ');
    s.io(magic, version);
    s.bytes(id.data(), 40);
    snes_->serialize(s);
    serialize_resampler(s);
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
    if (!check.ok() || magic != state_tag("SNST") || version < 1 || version > kStateVersion ||
        std::memcmp(id, want.data(), 40) != 0)
        return false;

    std::vector<std::uint8_t> undo;
    save_state(undo);
    StateIO s = StateIO::loader(data, size);
    s.io(magic, version);
    s.bytes(id, 40);
    snes_->serialize(s);
    if (version >= 2) serialize_resampler(s);
    if (!s.ok() || s.position() != size) {
        StateIO back = StateIO::loader(undo.data(), undo.size());
        back.io(magic, version);
        back.bytes(id, 40);
        snes_->serialize(back);
        update_frame();
        return false;
    }
    wake_random();  // a state from a release where they were all zeros
    pcm_.clear();  // sound from before the load
    update_frame();
    return true;
}

} // namespace offroad::snes
