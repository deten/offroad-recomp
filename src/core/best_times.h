#pragma once
// Time Trial results: the five best times on each track, kept in a small text file in the
// game's data folder, one line per time: "<track>=<ticks>,<date>", where the track is the
// game's number for it (0-15 on the arcade: the layout, plus 8 for the reverse direction; one
// made from its file for a player's own track, from 1000 on) and ticks are the race clock's.
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace offroad {

class BestTimes {
public:
    static constexpr int kKeep = 5;
    struct Entry {
        int ticks = 0;
        std::string date;  // YYYY-MM-DD
    };
    // A missing file is an empty list. Lines that don't parse are skipped.
    void load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
    // Adds a time; returns its place in the track's list (0 = the best), or -1 when it
    // isn't among the five best. A time equal to one already there goes after it.
    int add(int track, int ticks, const std::string& date);
    const std::vector<Entry>& list(int track) const;
    bool empty() const { return times_.empty(); }

private:
    std::map<int, std::vector<Entry>> times_;
};

std::string time_text_ms(int ms);  // "1:02.03", for the versions whose times are milliseconds
std::string today_date();  // YYYY-MM-DD, local time

} // namespace offroad
