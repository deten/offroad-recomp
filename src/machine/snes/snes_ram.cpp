#include "machine/snes/snes_ram.h"

#include <cstdio>

#include <algorithm>

namespace offroad::snes {

namespace {
// By layout number, as each track's name shows on screen in the race.
constexpr const char* kTracks[kTrackCount] = {
    "Blaster",      "Big Dukes",     "Sidewinder",    "Cliffhanger",     "Fandango", "Hurricane Gulch",
    "Huevos Grande", "Wipeout",      "Cutoff Pass",   "Boulder Hill",    "Redoubt-about", "Rio Trio",
    "Leapin' Lizards", "Shortcut",   "Pig Bog",       "Volcano Valley",
};

int bcd(std::uint8_t v) { return (v >> 4) * 10 + (v & 15); }

const char* ordinal(int n) {
    static const char* s[] = {"1st", "2nd", "3rd", "4th"};
    return n >= 1 && n <= 4 ? s[n - 1] : "";
}
} // namespace

int race_time_ms(const std::uint8_t* wram) {
    auto bcd = [](std::uint8_t b) { return (b >> 4) * 10 + (b & 15); };
    return bcd(wram[ram::kClock + 2]) * 10000 + bcd(wram[ram::kClock + 1]) * 100 + bcd(wram[ram::kClock]);
}

std::string race_time_text(int ms) {
    const int cs = (ms < 0 ? 0 : ms) / 10;
    char b[32];
    std::snprintf(b, sizeof b, "%d:%02d.%02d", cs / 6000, cs / 100 % 60, cs % 100);
    return b;
}

const char* track_name(int track) { return track >= 0 && track < kTrackCount ? kTracks[track] : nullptr; }

int RaceView::humans() const {
    int n = 0;
    for (const auto& d : driver) n += d.human ? 1 : 0;
    return n;
}

RaceView RaceView::read(const std::uint8_t* m) {
    RaceView v;
    v.attract = m[ram::kPlayers] == 0;
    v.racing = !v.attract && m[ram::kRacers] != 0 && m[ram::kMode] == ram::kRacing;
    // In a race, the players are the ones racing it; between races, the ones who joined.
    const int players = v.racing ? m[ram::kRacers] : m[ram::kPlayers];
    v.race = m[ram::kRace];
    if (v.racing) {
        v.track = m[ram::kTrack] & 15;
        v.reverse = m[ram::kReverse] != 0;
    }
    // The running order holds each driver once after the first checkpoint; before that, no
    // positions.
    bool seen[ram::kDrivers] = {};
    bool order_ok = true;
    for (int i = 0; i < ram::kDrivers; ++i) {
        const int d = m[ram::kOrder + i];
        if (d >= ram::kDrivers || seen[d]) order_ok = false;
        else seen[d] = true;
    }
    for (int d = 0; d < ram::kDrivers; ++d) {
        auto& dv = v.driver[d];
        dv.human = (players >> d) & 1;
        dv.laps = std::clamp(m[ram::kLap + d] - 1, 0, ram::kLapsPerRace);
        dv.nitro = bcd(m[ram::kNitro + d]);
        int money = 0;
        for (int i = 0; i < 6; ++i) money = money * 10 + std::int8_t(m[ram::kMoney + ram::kMoneyStride * d + i]);
        dv.money = money;
        if (order_ok)
            for (int i = 0; i < ram::kDrivers; ++i)
                if (m[ram::kOrder + i] == d) dv.position = i;
    }
    return v;
}

void Watcher::resync() {
    have_prev_ = false;
    result_in_ = 0;
}

void Watcher::update(const std::uint8_t* wram, std::vector<GameEvent>& out) {
    prev_ = now_;
    now_ = RaceView::read(wram);
    if (!have_prev_) {
        have_prev_ = true;
        return;
    }
    if (result_in_ > 0 && --result_in_ == 0)
        for (int d = 0; d < ram::kDrivers; ++d)
            if (finish_place_[d]) out.push_back({GameEventKind::RaceResult, d, finish_place_[d]});
    if (now_.racing && !prev_.racing) {
        std::fill(std::begin(nitros_used_), std::end(nitros_used_), 0);
        out.push_back({GameEventKind::RaceStart, -1, now_.track});
    }
    if (prev_.racing && !now_.racing && !now_.attract) {
        // The race is over: the running order is the finishing order.
        for (int d = 0; d < ram::kDrivers; ++d)
            finish_place_[d] = prev_.driver[d].human && prev_.driver[d].position >= 0 ? prev_.driver[d].position + 1 : 0;
        result_in_ = ram::kResultDelay;
    }
    if (!now_.racing || !prev_.racing) return;
    for (int d = 0; d < ram::kDrivers; ++d) {
        const auto &a = prev_.driver[d], &b = now_.driver[d];
        if (!b.human) continue;
        if (b.laps == a.laps + 1) out.push_back({GameEventKind::Lap, d, b.laps});
        if (b.nitro == a.nitro - 1) {
            ++nitros_used_[d];
            out.push_back({GameEventKind::Nitro, d, b.nitro});
        }
    }
}

std::string presence_text(const RaceView& v) {
    if (v.attract) return "On the title screen";
    if (!v.racing) return "Between races";
    std::string s = track_name(v.track) ? track_name(v.track) : "Racing";
    if (v.reverse) s += " (reverse)";
    for (const auto& p : v.driver) {
        if (!p.human) continue;
        s += ", lap " + std::to_string(std::min(p.laps + 1, ram::kLapsPerRace)) + " of " + std::to_string(ram::kLapsPerRace);
        if (p.position >= 0) s += std::string(", ") + ordinal(p.position + 1) + " place";
        break;
    }
    if (v.humans() > 1) s += " (" + std::to_string(v.humans()) + " players)";
    return s;
}

} // namespace offroad::snes
