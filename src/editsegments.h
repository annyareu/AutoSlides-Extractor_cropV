#pragma once
#include "motionplan.h"

// Extra editor marks are neutral. Export still consumes the original range
// list and its existing keep/exclude mode, never the neutral split points.
namespace EditSegments {
using MotionPlan::Range;
using MotionPlan::Time;
inline std::vector<Time> points(std::vector<Time> marks, const std::vector<Range>& ranges, Time duration) {
    marks.push_back(0);
    marks.push_back(duration);
    for (auto r : ranges) { marks.push_back(r.start); marks.push_back(r.end); }
    std::sort(marks.begin(), marks.end());
    marks.erase(std::remove_if(marks.begin(), marks.end(), [&](Time t){return t<0 || t>duration;}), marks.end());
    marks.erase(std::unique(marks.begin(), marks.end()),marks.end());
    return marks;
}
inline Range fragment(const std::vector<Time>& boundaries, Time at, bool before = false) {
    auto it = before ? std::lower_bound(boundaries.begin(),boundaries.end(),at)
                     : std::upper_bound(boundaries.begin(),boundaries.end(),at);
    if(it==boundaries.begin()) ++it;
    if(it==boundaries.end()) --it;
    return {*std::prev(it), *it};
}
inline std::vector<Range> set(std::vector<Range> ranges, Range r, bool marked, Time duration) {
    if(r.start<0 || r.end>duration || r.start>=r.end) throw std::invalid_argument("Invalid editor fragment");
    if(marked) { ranges.push_back(r); return MotionPlan::normalize(std::move(ranges),duration); }
    std::vector<Range> remaining;
    for(auto old:ranges) {
        if(old.end<=r.start || old.start>=r.end) { remaining.push_back(old); continue; }
        if(old.start<r.start) remaining.push_back({old.start,r.start});
        if(old.end>r.end) remaining.push_back({r.end,old.end});
    }
    return MotionPlan::normalize(std::move(remaining),duration);
}
// A single editing meaning: red ranges are always cuts, regardless of
// the import's or previous project's choice of saved vs removed intervals.
inline std::vector<Range> complement(const std::vector<Range>& ranges, Time duration) {
    std::vector<Range> result;
    Time cursor=0;
    for (auto r:MotionPlan::normalize(ranges,duration)) {
        if(cursor<r.start)result.push_back({cursor,r.start});
        cursor=r.end;
    }
    if(cursor<duration)result.push_back({cursor,duration});
    return result;
}
inline bool add(std::vector<Time>& marks,Time t,Time duration) {
    if(t<=0 || t>=duration || std::find(marks.begin(),marks.end(),t)!=marks.end()) return false;
    marks.push_back(t);std::sort(marks.begin(),marks.end());return true;
}
}
