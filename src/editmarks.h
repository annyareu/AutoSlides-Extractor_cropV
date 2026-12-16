#pragma once
#include "motionplan.h"
#include <string>
#include <string_view>

namespace EditMarks {
using MotionPlan::Range;
using MotionPlan::Time;
using Ranges = std::vector<Range>;
using View = std::string_view;

enum class Error { None, Empty, Syntax, Action, Bounds, NothingLeft };
struct Result {
    Ranges marks, kept;
    bool keep = false, usesChoice = false;
    Error error = Error::None;
    int line = 0;
};

// All internal bounds are microseconds and the end is exclusive.
inline Ranges subtract(const Ranges& source, const Ranges& cuts)
{
    Ranges answer;
    size_t i = 0;
    for (auto r : source) {
        while (i < cuts.size() && cuts[i].end <= r.start) ++i;
        for (; i < cuts.size() && cuts[i].start < r.end; ++i) {
            if (r.start < cuts[i].start) answer.push_back({r.start, cuts[i].start});
            r.start = cuts[i].end;
            if (r.start >= r.end) break;
        }
        if (r.start < r.end) answer.push_back(r);
    }
    return answer;
}

inline View trim(View v)
{
    auto start = v.find_first_not_of(" \t\r\n");
    if (start == View::npos) return {};
    return v.substr(start, v.find_last_not_of(" \t\r\n") - start + 1);
}
inline bool digits(View v) { return !v.empty() && v.find_first_not_of("0123456789") == View::npos; }

inline Time readTime(View v, bool seconds = false)
{
    v = trim(v);
    View fraction;
    auto decimal = v.find_first_of(".,");
    if (decimal != View::npos) {
        fraction = v.substr(decimal + 1);
        v = v.substr(0, decimal);
        if (!digits(fraction) || fraction.size() > 6) return -1;
    }
    // A three-digit last field is also accepted as milliseconds, e.g. 17:22:222.
    auto last = v.rfind(':');
    if (decimal == View::npos && last != View::npos && v.find(':') != last && v.size() - last == 4) {
        fraction = v.substr(last + 1);
        if (!digits(fraction)) return -1;
        v = v.substr(0, last);
    }
    if (!seconds && v.find(':') == View::npos) return -1;
    Time value = 0;
    for (int field = 0; ; ++field) {
        auto sep = v.find(':');
        auto part = v.substr(0, sep);
        if (field > 2 || part.size() > 9 || !digits(part)) return -1;
        int n = 0;
        for (char c : part) n = n * 10 + c - '0';
        if (field && (n >= 60 || part.size() > 2)) return -1;
        value = value * 60 + n;
        if (sep == View::npos) break;
        v.remove_prefix(sep + 1);
    }
    for (size_t i = 0; i < 6; ++i)
        value = value * 10 + (i < fraction.size() ? fraction[i] - '0' : 0);
    return value;
}

inline Range readShortRange(View start, View end)
{
    start = trim(start);
    end = trim(end);
    // In a pair such as 23:00:00-55:21:444 the three-digit field establishes
    // MM:SS:milliseconds for both sides. A zero fraction may be shortened.
    auto colonMillis = [](View stamp) {
        return std::count(stamp.begin(), stamp.end(), ':') == 2 &&
               stamp.size() - stamp.rfind(':') == 4 && digits(stamp.substr(stamp.size() - 3));
    };
    auto zeroMillis = [](View stamp) {
        return std::count(stamp.begin(), stamp.end(), ':') == 2 &&
               stamp.substr(stamp.rfind(':')) == ":00";
    };
    if (colonMillis(end) && zeroMillis(start)) start.remove_suffix(3);
    if (colonMillis(start) && zeroMillis(end)) end.remove_suffix(3);
    return {readTime(start), readTime(end)};
}

inline View word(View& v)
{
    auto token = v.substr(0, v.find_first_of(" \t"));
    v = trim(v.substr(token.size()));
    return token;
}

inline Result parse(View text, Time duration, bool keepUnmarked = true)
{
    Result result;
    Ranges saves, cuts;
    if (text.substr(0, 3) == "\xef\xbb\xbf") text.remove_prefix(3);
    const bool subtitles = text.find("-->") != View::npos;
    bool caption = false;
    int line = 0;
    auto fail = [&](Error error) {
        result.error = error;
        result.line = line;
        return result;
    };
    while (!text.empty()) {
        auto eol = text.find_first_of("\r\n");
        View v = trim(text.substr(0, eol));
        ++line;
        if (eol == View::npos) text = {};
        else {
            if (text.substr(eol, 2) == "\r\n") ++eol;
            text.remove_prefix(eol + 1);
        }
        if (v.empty()) { caption = false; continue; }
        Range r;
        bool keep = keepUnmarked;
        if (subtitles) {
            auto arrow = v.find("-->");
            if (arrow == View::npos) {
                if (caption || digits(v)) continue;
                return fail(Error::Syntax);
            }
            View end = trim(v.substr(arrow + 3));
            r = {readTime(v.substr(0, arrow)), readTime(word(end))};
            result.usesChoice = true;
            caption = true;
        } else {
            if (v.front() == '#') continue;
            bool edl = false;
            const auto first = v.front();
            if ((first == 'S' || first == 's' || first == 'D' || first == 'd') &&
                v.size() > 1 && (v[1] == ' ' || v[1] == '\t' || (v[1] >= '0' && v[1] <= '9'))) {
                keep = first == 'S' || first == 's';
                v = trim(v.substr(1));
            } else if (v.find('-') == View::npos && v.find("–") == View::npos &&
                       v.find("—") == View::npos && v.find(" по ") == View::npos) {
                // MPlayer/Kodi EDL. Never convert mute or scene markers into cuts.
                auto begin = word(v);
                auto end = word(v);
                if (v.empty()) return fail(Error::Syntax);
                if (v != "0") return fail(Error::Action);
                r = {readTime(begin, true), readTime(end, true)};
                keep = false;
                edl = true;
            } else {
                result.usesChoice = true;
                for (View prefix : {View("смотреть с "), View("Смотреть с "), View("с "), View("С ")})
                    if (v.substr(0, prefix.size()) == prefix) { v = trim(v.substr(prefix.size())); break; }
            }
            if (!edl) {
                bool split = false;
                for (View sep : {View("-"), View("–"), View("—"), View(" по ")}) {
                    auto at = v.find(sep);
                    if (at == View::npos) continue;
                    r = readShortRange(v.substr(0, at), v.substr(at + sep.size()));
                    split = true;
                    break;
                }
                if (!split) return fail(Error::Syntax);
            }
        }
        if (r.start < 0 || r.end < 0) return fail(Error::Syntax);
        if (r.end <= r.start || r.end > duration) return fail(Error::Bounds);
        (keep ? saves : cuts).push_back(r);
    }
    if (saves.empty() && cuts.empty()) return fail(Error::Empty);
    result.keep = !saves.empty();
    saves = result.keep ? MotionPlan::normalize(std::move(saves), duration) : Ranges{{0, duration}};
    cuts = MotionPlan::normalize(std::move(cuts), duration);
    result.kept = subtract(saves, cuts);
    if (result.kept.empty()) return fail(Error::NothingLeft);
    result.marks = result.keep ? result.kept : std::move(cuts);
    return result;
}

inline std::string timeText(Time t, bool seconds = false)
{
    auto two = [](Time n) { return (n < 10 ? "0" : "") + std::to_string(n); };
    auto whole = t / 1000000;
    auto s = seconds ? std::to_string(whole) :
        (whole >= 3600 ? two(whole / 3600) + ":" : "") + two(whole / 60 % 60) + ":" + two(whole % 60);
    if (t % 1000000) {
        s += "." + std::to_string(1000000 + t % 1000000).substr(1);
        while (s.back() == '0') s.pop_back();
    }
    return s;
}

inline std::string format(const Ranges& marks, bool keep, Time duration, bool edl = false)
{
    std::string text;
    auto ranges = MotionPlan::normalize(marks, duration);
    if (edl && keep) ranges = subtract({{0, duration}}, ranges);
    for (auto r : ranges) {
        if (edl) text += timeText(r.start, true) + " " + timeText(r.end, true) + " 0\n";
        else text += (keep ? "S" : "D") + timeText(r.start) + "-" + timeText(r.end) + "\n";
    }
    return text;
}
} // namespace EditMarks
