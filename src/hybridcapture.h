#pragma once
#include "motionplan.h"
#include <deque>

// The existing slide detector owns quiet sections. A short cluster of
// changes merely asks for more detailed analysis; it does not select full
// frame-rate video. Continuous video has a separate decision.
namespace ASEScreen {
class BurstGate {
    using Time=MotionPlan::Time;
    std::deque<Time> recent_;
    std::vector<MotionPlan::Range> ranges_;
    Time duration_,window_,tail_;
public:
    explicit BurstGate(Time duration,Time window=3000000,Time tail=1800000)
        :duration_(duration),window_(window),tail_(tail){}
    bool active(Time t) const {return !ranges_.empty() && t<ranges_.back().end && t>=ranges_.back().start;}
    void event(Time t){
        if(t<0||t>=duration_)return;
        while(!recent_.empty() && recent_.front()<t-window_)recent_.pop_front();
        if(recent_.empty()||recent_.back()<t)recent_.push_back(t);
        if(active(t)){
            ranges_.back().end=std::min(duration_,t+tail_);
        }else if(recent_.size()>=3){
            MotionPlan::Range r{std::max<Time>(0,recent_.front()-200000),
                               std::min(duration_,t+tail_)};
            if(!ranges_.empty()&&r.start<=ranges_.back().end)
                ranges_.back().end=r.end;
            else ranges_.push_back(r);
        }
    }
    const std::vector<MotionPlan::Range>& ranges() const{return ranges_;}
};
inline std::vector<MotionPlan::Range> baselineBursts(const std::vector<MotionPlan::Time>& times,
                                                     MotionPlan::Time duration){
    BurstGate gate(duration,5500000,1800000);
    for(auto t:times)if(t>0)gate.event(t);
    return gate.ranges();
}
inline bool inside(const std::vector<MotionPlan::Range>& ranges,MotionPlan::Time t){
    auto it=std::upper_bound(ranges.begin(),ranges.end(),t,
        [](auto time,const auto& r){return time<r.start;});
    return it!=ranges.begin()&&t<std::prev(it)->end;
}
}
