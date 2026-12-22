#include "machine/nes/nes_ram.h"

#include <algorithm>
#include <utility>

namespace offroad::nes {

namespace {
// By layout number, as each track's name shows on its billboard.
constexpr const char* kTracks[kTrackCount] = {
    "Sidewinder", "Huevos Grande", "Big Dukes", "Hurricane Gulch", "Wipeout", "Fandango", "Blaster", "Cliffhanger",
};

const char* ordinal(int n) {
    static const char* s[] = {"1st", "2nd", "3rd", "4th"};
    return n >= 1 && n <= 4 ? s[n - 1] : "";
}

std::uint16_t screen(const std::uint8_t* m) { return std::uint16_t(m[ram::kScreen] | m[ram::kScreen + 1] << 8); }
} // namespace

const char* track_name(int track) { return track >= 0 && track < kTrackCount ? kTracks[track] : nullptr; }

int race_time_ms(const std::uint8_t* m) {
    const std::uint8_t* d = m + ram::kClock;
    return d[0] * 10000 + d[1] * 1000 + d[2] * 100 + d[3] * 10;
}

int RaceView::humans() const {
    int n = 0;
    for (const auto& t : truck) n += t.human ? 1 : 0;
    return n;
}

RaceView RaceView::read(const std::uint8_t* m, const ram::Screens& screens) {
    RaceView v;
    v.attract = m[ram::kPlaying] == 0;
    const std::uint16_t at = screen(m);
    v.racing = !v.attract && (at == screens.race || at == screens.paused);
    v.paused = v.racing && at == screens.paused;
    v.race = m[ram::kRace];
    if (v.racing) {
        v.track = m[ram::kTrack] & 7;
        v.reverse = (m[ram::kTrack] & 8) != 0;
    }
    // While a race loads, the game unpacks pictures over $0706-$0745 and puts back what was
    // there: the number of players reads as nonsense for those frames.
    const int players = v.attract || m[ram::kPlayers] > ram::kTrucks ? 0 : m[ram::kPlayers];
    for (int t = 0; t < ram::kTrucks; ++t) {
        auto& tv = v.truck[t];
        const std::uint8_t* r = m + ram::kTruck + ram::kTruckSize * t;
        tv.human = t < players && m[ram::kOut + t] == 0;
        tv.laps = std::clamp(r[ram::kLap] - 1, 0, ram::kLapsPerRace);
        tv.nitro = r[ram::kNitro];
        for (int i = 0; i < 8; ++i) tv.money = tv.money * 10 + std::min<int>(r[ram::kMoney + i], 9);
        tv.checkpoint = v.reverse ? r[ram::kCheckpoint] : -r[ram::kCheckpoint];
        tv.airborne = r[ram::kAirborne] != 0;
        tv.knock = m[ram::kKnock + t];
        for (int o = 0; o < ram::kTrucks; ++o)
            if (o != t) tv.contact[o] = std::max(m[ram::kContact + 4 * o + t], m[ram::kContact + 4 * t + o]);
    }
    return v;
}

void Watcher::resync() {
    have_prev_ = false;
    result_due_ = false;
    result_in_ = 0;
    order_known_ = false;
    std::fill(std::begin(air_), std::end(air_), 0);
}

int Watcher::position(int truck) const {
    if (!order_known_ || !now_.racing) return -1;
    return int(std::find(std::begin(order_), std::end(order_), truck) - std::begin(order_));
}

void Watcher::update_order() {
    auto progress = [](const TruckView& t) { return std::pair(t.laps, t.checkpoint); };
    bool moved = false;
    for (int t = 0; t < ram::kTrucks; ++t) moved = moved || progress(now_.truck[t]) != progress(prev_.truck[t]);
    if (!moved) return;
    std::stable_sort(std::begin(order_), std::end(order_),
                     [&](int a, int b) { return progress(now_.truck[a]) > progress(now_.truck[b]); });
    order_known_ = true;
}

void Watcher::update(const std::uint8_t* m, std::vector<GameEvent>& out) {
    prev_ = now_;
    now_ = RaceView::read(m, screens_);
    if (!have_prev_) {
        have_prev_ = true;
        return;
    }
    if (now_.racing && !prev_.racing) {
        std::fill(std::begin(nitros_used_), std::end(nitros_used_), 0);
        std::fill(std::begin(place_), std::end(place_), 0);
        std::fill(std::begin(air_), std::end(air_), 0);
        for (int t = 0; t < ram::kTrucks; ++t) order_[t] = t;
        order_known_ = false;
        result_due_ = false;
        out.push_back({GameEventKind::RaceStart, -1, now_.track});
    }
    if (prev_.racing && !now_.racing) {
        result_due_ = !now_.attract;
        result_in_ = ram::kResultDelay;
    }
    // The race over, the track fades, and the results screen comes up with the order worked out.
    if (result_due_ && screen(m) == screens_.menu && --result_in_ == 0) {
        result_due_ = false;
        for (int t = 0; t < ram::kTrucks; ++t)
            for (int i = 0; i < ram::kTrucks; ++i)
                if (m[ram::kOrder + i] == t) {
                    place_[t] = i + 1;
                    if (now_.truck[t].human) out.push_back({GameEventKind::RaceResult, t, i + 1});
                }
    }
    if (!now_.racing || !prev_.racing) return;
    update_order();
    for (int t = 0; t < ram::kTrucks; ++t) {
        const auto &a = prev_.truck[t], &b = now_.truck[t];
        if (b.nitro == a.nitro - 1) ++nitros_used_[t];
        if (!b.human) continue;
        if (b.laps == a.laps + 1) out.push_back({GameEventKind::Lap, t, b.laps});
        if (b.nitro == a.nitro - 1) out.push_back({GameEventKind::Nitro, t, b.nitro});
        // On the arcade's scale, which starts at 64: the longest jumps, around 24 frames, make
        // its hardest landings.
        if (a.airborne && !b.airborne && air_[t] >= ram::kLongJump)
            out.push_back({GameEventKind::Landing, t, 64 + 9 * (air_[t] - ram::kLongJump)});
        if (!b.airborne) air_[t] = 0;
        else if (!now_.paused) ++air_[t];
        bool touching = false;
        for (int o = 0; o < ram::kTrucks; ++o) {
            if (b.contact[o] && !a.contact[o]) out.push_back({GameEventKind::Bump, t, o});
            touching = touching || b.contact[o];
        }
        // A truck run into is knocked back like one that hits a wall.
        if (b.knock == 3 && a.knock != 3 && !touching) out.push_back({GameEventKind::WallHit, t, 0});
    }
}

std::string presence_text(const Watcher& w) {
    const RaceView& v = w.view();
    if (v.attract) return "On the title screen";
    if (!v.racing) return v.race == 0 ? "Getting ready to race" : "Between races";
    std::string s = track_name(v.track) ? track_name(v.track) : "Racing";
    if (v.reverse) s += " (reverse)";
    for (int t = 0; t < ram::kTrucks; ++t) {
        if (!v.truck[t].human) continue;
        s += ", lap " + std::to_string(std::min(v.truck[t].laps + 1, ram::kLapsPerRace)) + " of " + std::to_string(ram::kLapsPerRace);
        if (w.position(t) >= 0) s += std::string(", ") + ordinal(w.position(t) + 1) + " place";
        break;
    }
    if (v.humans() > 1) s += " (" + std::to_string(v.humans()) + " players)";
    return s;
}

} // namespace offroad::nes
