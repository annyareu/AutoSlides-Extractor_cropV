#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace MotionPlan {
using Time = std::int64_t;
struct Range { Time start=0, end=0; };
inline bool operator==(Range a, Range b) { return a.start==b.start && a.end==b.end; }
inline std::vector<Range> normalize(std::vector<Range> ranges, Time duration) {
    if (duration<=0) throw std::invalid_argument("Invalid video duration");
    for (auto r:ranges) if (r.start<0 || r.end<=r.start || r.end>duration)
        throw std::invalid_argument("Invalid motion interval");
    std::sort(ranges.begin(),ranges.end(),[](auto a,auto b){return a.start<b.start;});
    std::vector<Range> merged;
    for (auto r:ranges) {
        if (!merged.empty() && r.start<=merged.back().end) merged.back().end=std::max(merged.back().end,r.end);
        else merged.push_back(r);
    }
    return merged;
}
class StableRuns {
public:
    StableRuns(Time duration, Time minimumStill, Time padding=0)
        : duration_(duration), minimum_(minimumStill), padding_(padding) {
        if (duration<=0 || minimumStill<=0 || padding<0) throw std::invalid_argument("Invalid scan parameters");
    }
    void observe(Time t, bool differsFromAnchor) {
        if (finished_ || t<0 || t>=duration_ || (seen_ && t<=last_))
            throw std::invalid_argument("Invalid or discontinuous decoded timestamp");
        if (!seen_) {start_=t;seen_=true;count_=1;if(t>0) add(0,t);}
        else if (differsFromAnchor) {close(t);start_=t;count_=1;}
        else ++count_;
        last_=t;
    }
    std::vector<Range> finish() {
        if (finished_) throw std::logic_error("Scan already finished");
        finished_=true;
        if (!seen_) throw std::runtime_error("No decoded video frames");
        close(duration_);
        return normalize(ranges_,duration_);
    }
private:
    void add(Time a,Time b) {
        a=padding_>a?0:a-padding_; b=padding_>duration_-b?duration_:b+padding_;
        if (!ranges_.empty() && a<=ranges_.back().end) ranges_.back().end=std::max(ranges_.back().end,b);
        else ranges_.push_back({a,b});
    }
    void close(Time end) {if (count_<2 || end-start_<minimum_) add(start_,end);}
    Time duration_,minimum_,padding_,start_=0,last_=0;
    std::uint64_t count_=0;bool seen_=false,finished_=false;
    std::vector<Range> ranges_;
};
inline std::vector<Range> expandToBoundaries(const std::vector<Range>& ranges,
                                             const std::vector<Time>& boundaries) {
    if(boundaries.size()<2 || boundaries.front()!=0 || boundaries.back()<=0 ||
       std::adjacent_find(boundaries.begin(),boundaries.end(),[](auto a,auto b){return a>=b;})!=boundaries.end())
        throw std::invalid_argument("Invalid IDR boundaries");
    auto out=normalize(ranges,boundaries.back());
    for(auto& r:out) {
        r.start=*std::prev(std::upper_bound(boundaries.begin(),boundaries.end(),r.start));
        r.end=*std::lower_bound(boundaries.begin(),boundaries.end(),r.end);
    }
    return normalize(out,boundaries.back());
}
}
