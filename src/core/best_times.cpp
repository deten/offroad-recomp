#include "core/best_times.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>

#include <SDL3/SDL.h>

namespace offroad {

void BestTimes::load(const std::filesystem::path& file) {
    times_.clear();
    std::ifstream f(file);
    std::string line;
    while (std::getline(f, line)) {
        int track = -1, ticks = 0;
        char date[16] = {};
        if (std::sscanf(line.c_str(), "%d=%d,%15s", &track, &ticks, date) < 2) continue;
        if (track < 0 || track > 255 || ticks <= 0) continue;
        add(track, ticks, date);
    }
}

bool BestTimes::save(const std::filesystem::path& file) const {
    std::ostringstream out;
    for (const auto& [track, list] : times_)
        for (const auto& e : list) out << track << '=' << e.ticks << ',' << e.date << '\n';
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto tmp = file;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << out.str();
        if (!f) return false;
    }
    std::filesystem::rename(tmp, file, ec);
    return !ec;
}

int BestTimes::add(int track, int ticks, const std::string& date) {
    auto& v = times_[track];
    const auto at = std::upper_bound(v.begin(), v.end(), ticks, [](int t, const Entry& e) { return t < e.ticks; });
    const int place = int(at - v.begin());
    if (place >= kKeep) return -1;
    v.insert(at, Entry{ticks, date});
    if (int(v.size()) > kKeep) v.resize(kKeep);
    return place;
}

const std::vector<BestTimes::Entry>& BestTimes::list(int track) const {
    static const std::vector<Entry> none;
    const auto it = times_.find(track);
    return it == times_.end() ? none : it->second;
}

std::string time_text_ms(int ms) {
    const int cs = (ms < 0 ? 0 : ms) / 10;
    char b[32];
    std::snprintf(b, sizeof b, "%d:%02d.%02d", cs / 6000, cs / 100 % 60, cs % 100);
    return b;
}

std::string today_date() {
    SDL_Time now = 0;
    SDL_DateTime dt{};
    if (!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &dt, true)) return "";
    char b[16];
    std::snprintf(b, sizeof b, "%04d-%02d-%02d", dt.year, dt.month, dt.day);
    return b;
}

} // namespace offroad
