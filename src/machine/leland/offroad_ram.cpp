#include "machine/leland/offroad_ram.h"

#include <algorithm>
#include <cstdio>

namespace offroad::leland {

namespace {
struct TrackKey { std::uint8_t a, b; const char* name; };
// (E00E, E010) while racing, read off each track's name on screen.
constexpr TrackKey kTracks[kTrackCount] = {
    {38, 128, "Fandango"},  {104, 178, "Huevos Grande"}, {248, 35, "Sidewinder"}, {26, 198, "Big Dukes"},
    {30, 212, "Blaster"},   {144, 34, "Hurricane Gulch"}, {26, 140, "Cliffhanger"},
};

const char* ordinal(int n) {
    static const char* s[] = {"1st", "2nd", "3rd", "4th"};
    return n >= 1 && n <= 4 ? s[n - 1] : "";
}
} // namespace

const char* layout_name(int layout) {
    static const char* names[kLayoutCount] = {"Blaster",  "Big Dukes",       "Sidewinder",    "Cliffhanger",
                                              "Fandango", "Hurricane Gulch", "Huevos Grande", "Wipeout"};
    return layout >= 0 && layout < kLayoutCount ? names[layout] : nullptr;
}

std::string race_time_text(int ticks) {
    // Hundredths as the game's results screen shows them: 2,944 ticks is 89.21 s.
    const long long cs = (long long)(ticks < 0 ? 0 : ticks) * 100 / 33;
    char b[32];
    std::snprintf(b, sizeof b, "%lld:%02lld.%02lld", cs / 6000, cs / 100 % 60, cs % 100);
    return b;
}

const char* track_name(int track) { return track >= 0 && track < kTrackCount ? kTracks[track].name : nullptr; }

int GameView::humans() const {
    int n = 0;
    for (const auto& t : truck) n += t.human ? 1 : 0;
    return n;
}

GameView GameView::read(const std::uint8_t* m) {
    GameView v;
    v.attract = m[ram::kAttract] == 1;
    v.racing = (m[ram::kStateRoutine] | (m[ram::kStateRoutine + 1] << 8)) == ram::kRaceRoutine;
    if (v.racing)
        for (int i = 0; i < kTrackCount; ++i)
            if (m[ram::kTrackA] == kTracks[i].a && m[ram::kTrackB] == kTracks[i].b) v.track = i;
    for (int t = 0; t < ram::kTrucks; ++t) {
        const std::uint8_t* r = m + ram::truck(t);
        auto& tv = v.truck[t];
        tv.human = r[ram::kHuman] == 1;
        tv.laps = r[ram::kLaps];
        tv.position = r[ram::kPosition];
        tv.place = r[ram::kPlace];
        tv.nitro = r[ram::kNitro];
        tv.money = r[ram::kMoney] | (r[ram::kMoney + 1] << 8);
        tv.vertical_speed = std::int16_t(r[ram::kVerticalSpeed] | (r[ram::kVerticalSpeed + 1] << 8));
        tv.wall_contact = r[ram::kWallContact];
    }
    for (int p = 0; p < ram::kPairCount; ++p) v.touching[p] = m[ram::kBumpPairs + p] == 1;
    return v;
}

void GameWatcher::update(const std::uint8_t* master_ram, std::vector<GameEvent>& out) {
    prev_ = now_;
    now_ = GameView::read(master_ram);
    if (!have_prev_) {
        have_prev_ = true;
        return;
    }
    if (now_.attract) return;  // demo race, or nobody playing
    if (now_.racing && !prev_.racing) {
        std::fill(std::begin(nitros_used_), std::end(nitros_used_), 0);
        out.push_back({GameEventKind::RaceStart, -1, now_.track});
    }
    for (int t = 0; t < ram::kTrucks; ++t) {
        const auto &a = prev_.truck[t], &b = now_.truck[t];
        if (!b.human) continue;
        if (now_.racing && b.laps == a.laps + 1) out.push_back({GameEventKind::Lap, t, b.laps});
        if (now_.racing && b.nitro == a.nitro - 1) {
            ++nitros_used_[t];
            out.push_back({GameEventKind::Nitro, t, b.nitro});
        }
        if (a.place == 0 && b.place >= 1 && b.place <= 4) out.push_back({GameEventKind::RaceResult, t, b.place});
        // Coming down hard, then bouncing back: the moment the game plays its landing thud.
        if (now_.racing && a.vertical_speed <= ram::kHardLanding && b.vertical_speed > a.vertical_speed + 32)
            out.push_back({GameEventKind::Landing, t, -a.vertical_speed});
        if (now_.racing && a.wall_contact == 0 && b.wall_contact > 0) out.push_back({GameEventKind::WallHit, t, 0});
    }
    if (now_.racing) {
        for (int p = 0; p < ram::kPairCount; ++p) {
            if (prev_.touching[p] || !now_.touching[p]) continue;
            const int t0 = ram::kPair[p][0], t1 = ram::kPair[p][1];
            if (now_.truck[t0].human) out.push_back({GameEventKind::Bump, t0, t1});
            if (now_.truck[t1].human) out.push_back({GameEventKind::Bump, t1, t0});
        }
    }
}

std::string presence_text(const GameView& v) {
    if (v.attract) return "On the title screen";
    if (!v.racing) return "In the Speed Shop";
    std::string s = track_name(v.track) ? track_name(v.track) : "Racing";
    int player = -1;
    for (int t = 0; t < ram::kTrucks; ++t)
        if (v.truck[t].human) { player = t; break; }
    if (player >= 0) {
        const auto& p = v.truck[player];
        s += ", lap " + std::to_string(std::min(p.laps + 1, ram::kLapsPerRace)) + " of " +
             std::to_string(ram::kLapsPerRace) + ", " + ordinal(p.position + 1) + " place";
    }
    if (v.humans() > 1) s += " (" + std::to_string(v.humans()) + " players)";
    return s;
}


std::uint16_t menu_task(const std::uint8_t* master_ram, int player) {
    const std::uint8_t* p = master_ram + 0x100 * (player + 1);
    return std::uint16_t(p[0x05] | p[0x06] << 8);
}

std::optional<MenuJump> menu_jump(const std::uint8_t* master_ram, int player, int vertical, int from) {
    // Each player's panel keeps its task at E1x5 (x the player, 1-3), the grid cursor at
    // E1x6E and the country list's at E1x77.
    const std::uint16_t task = menu_task(master_ram, player);
    const std::uint16_t base = std::uint16_t(0x100 * (player + 1));
    struct Grid {
        std::uint16_t task;
        int first, last;  // cursor values, in reading order
        int columns;
    };
    static constexpr Grid kGrids[] = {
        {0x4653, 0, 28, 5},   // initials: A-Z, space, back, SKIP
        {0x4d8a, 0, 13, 3},   // birth month: JAN-DEC, back, SKIP
        {0x4ef1, 0, 32, 5},   // birth day: 1-31, back, SKIP
        {kYearTask, 0, 99, 5},  // birth year, the year itself: 00-99, the list scrolling to 00-29 above 30
    };
    MenuJump j;
    j.task = task;
    for (const Grid& g : kGrids) {
        if (g.task != task) continue;
        j.addr = std::uint16_t(base + 0x6e);
        const int at = from >= 0 ? from : master_ram[j.addr];
        if (at < g.first || at > g.last) return std::nullopt;
        const int row = (at - g.first) / g.columns, last_row = (g.last - g.first) / g.columns;
        if (vertical < 0 && row == 0) return std::nullopt;
        if (vertical > 0 && row == last_row) return std::nullopt;
        j.target = std::min(at + g.columns * vertical, g.last);  // down to a short last row: its end
        j.dir = vertical;
        return j;
    }
    if (task == 0x5690) {  // country: a list of 8, top to bottom
        j.addr = std::uint16_t(base + 0x77);
        const int at = from >= 0 ? from : master_ram[j.addr];
        if (at + vertical < 0 || at + vertical > 7) return std::nullopt;
        j.target = at + vertical;
        j.dir = vertical;
        return j;
    }
    if (task == 0x4019) {  // Speed Shop: two columns of three, the cursor going clockwise
        // Left column top to bottom: 0 1 2. Right column: 4 3 5. Clockwise: 0 4 3 5 2 1.
        j.addr = std::uint16_t(base + 0x6e);
        const int at = from >= 0 ? from : master_ram[j.addr];
        static constexpr int kLeft[] = {0, 1, 2}, kRight[] = {4, 3, 5};
        for (int r = 0; r < 3; ++r) {
            const int to = r + vertical;
            if (to < 0 || to > 2) continue;
            if (at == kLeft[r]) { j.target = kLeft[to]; j.dir = -vertical; return j; }
            if (at == kRight[r]) { j.target = kRight[to]; j.dir = vertical; return j; }
        }
    }
    return std::nullopt;
}

} // namespace offroad::leland
