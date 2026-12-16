#pragma once
#include "motionplan.h"
#include <cmath>

// All edits are half-open in source display time. Audio and video use the
// same normalized list. No source frames are synthesized from a nominal FPS.
namespace CapturePlan {
using MotionPlan::Range;
using MotionPlan::Time;
struct Observation { Time pts; bool changed; bool quick=false; };
struct Frame { Time source, output; };
inline Time length(const std::vector<Range>& keep) {
    Time result=0;
    for (auto r:keep) result+=r.end-r.start;
    return result;
}

inline std::vector<Frame> select(const std::vector<Observation>& observations,
                                const std::vector<Range>& keep,
                                const std::vector<Range>& live, Time repeat) {
    std::vector<Frame> frames;
    size_t i=0, j=0;
    Time offset=0;
    for(auto cut:keep) {
        while(i<observations.size() && observations[i].pts<cut.start) ++i;
        bool first=true, previouslyLive=false;
        while(i<observations.size() && observations[i].pts<cut.end) {
            const auto o=observations[i++];
            while(j<live.size() && live[j].end<=o.pts) ++j;
            const bool moving=j<live.size() && live[j].start<=o.pts;
            const auto t=first ? offset : offset+o.pts-cut.start;
            if(first || moving || previouslyLive || o.changed ||
               (repeat>0 && t-frames.back().output>=repeat))
                frames.push_back({o.pts,t});
            first=false;
            previouslyLive=moving;
        }
        // Never leak content from the discarded side of a sub-frame cut.
        if(first) throw std::invalid_argument("No source frame inside a kept clip. Widen the selection.");
        offset+=cut.end-cut.start;
    }
    return frames;
}

// Convert a source sample block into disjoint slices on the output clock.
// Rounding the cumulative target avoids one rounding error per join.
struct Slice { int from, count; Time destination; };
class AudioCuts {
    struct Window { Time start,end,destination; };
    std::vector<Window> windows_;
    size_t index_=0;
public:
    AudioCuts(const std::vector<Range>& keep, int rate) {
        auto samples=[rate](Time t)->Time {return std::llround(t*double(rate)/1000000.0);};
        Time cursor=0;
        for(auto r:keep) {
            auto start=samples(r.start), dest=samples(cursor);
            cursor+=r.end-r.start;
            windows_.push_back({start,start+samples(cursor)-dest,dest});
        }
    }
    std::vector<Slice> slices(Time first,int count) {
        std::vector<Slice> result;
        while(index_<windows_.size() && windows_[index_].end<=first)++index_;
        for(size_t j=index_;j<windows_.size() && windows_[j].start<first+count;++j){
            const auto& w=windows_[j];
            auto a=std::max(first,w.start), b=std::min(first+count,w.end);
            if(a<b) result.push_back({int(a-first),int(b-a),w.destination+a-w.start});
        }
        return result;
    }
};
}
