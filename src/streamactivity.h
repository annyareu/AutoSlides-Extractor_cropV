#pragma once
#include "motionplan.h"
#include <cstddef>
#include <cstdlib>

namespace ASEScreen {
// Dense, sustained changes distinguish continuous video from brief screen
// interactions. The input is already masked by the analysis-area selection.
class StreamActivity {
    using Time = MotionPlan::Time;
    std::vector<unsigned char> previous_;
    std::vector<MotionPlan::Range> ranges_;
    Time start_=-1,last_=0,lastFrame_=0,duration_,minimum_;
    int tolerance_;
    int count_=0;
    bool rawDense_=false;
    void close() {
        if(start_>=0 && last_-start_>=minimum_ && count_ >= 7)
            ranges_.push_back({start_,std::min(duration_,last_+120000)});
        start_=-1;count_=0;
    }
public:
    explicit StreamActivity(Time duration,Time minimum=650000,int tolerance=16):duration_(duration),minimum_(minimum),tolerance_(tolerance){}
    void observe(const unsigned char* bgr,std::size_t stride,int w,int h,Time t,bool ignoreDense=false) {
        const int sx=std::max(1,w/240),sy=std::max(1,h/135);
        const int nx=(w+sx-1)/sx,ny=(h+sy-1)/sy;
        const auto n=std::size_t(nx)*ny*3;
        const bool valid=previous_.size()==n;
        if(!valid)previous_.resize(n);
        int changed=0,activeCells=0;
        for(int cy=0;cy<ny;cy+=8)for(int cx=0;cx<nx;cx+=8){
            int cellChange=0,cellCount=0;
            for(int y=cy;y<std::min(ny,cy+8);++y)for(int x=cx;x<std::min(nx,cx+8);++x){
                auto* old=previous_.data()+3*(std::size_t(y)*nx+x);
                const auto* cur=bgr+std::size_t(y*sy)*stride+3*x*sx;
                const int d=std::max({std::abs(int(cur[0])-old[0]),std::abs(int(cur[1])-old[1]),std::abs(int(cur[2])-old[2])});
                if(valid && d>=std::max(8,tolerance_+2))++cellChange;
                for(int c=0;c<3;++c)old[c]=cur[c];
                ++cellCount;
            }
            changed+=cellChange;
            if(cellChange*5>=cellCount)++activeCells;
        }
        // A cursor or small caret cannot satisfy either spatial requirement.
        rawDense_=valid && changed*100>=nx*ny*6 && activeCells*100>=((nx+7)/8)*((ny+7)/8)*14;
        const bool dense=!ignoreDense && rawDense_;
        if(start_>=0 && t-last_>180000)close();
        if(dense){
            if(start_<0)start_=lastFrame_;
            last_=t;++count_;
        }
        lastFrame_=t;
    }
    bool denseNow()const{return rawDense_;}
    std::vector<MotionPlan::Range> finish() {
        close();
        auto ranges=MotionPlan::normalize(ranges_,duration_);
        std::vector<MotionPlan::Range> merged;
        for(auto r:ranges){
            if(!merged.empty()&&r.start-merged.back().end<=800000)merged.back().end=r.end;
            else merged.push_back(r);
        }
        return merged;
    }
};

// Classifies contiguous non-black NO_ZOOM spans as embedded VIDEO vs STATIC
// using the exact thresholds from ase_smartcopy_v3.py (skipping first 3 entry frames).
struct NoZoomSpanStats {
    double activeFrac = 0.0;
    double avgLpRightPct = 0.0;
    int innerFrames = 0;
    MotionPlan::Time durationUs = 0;
};

inline bool isVideoNoZoomSpan(const NoZoomSpanStats& s) {
    return s.durationUs >= 1500000 && s.innerFrames >= 1 &&
           (s.activeFrac >= 0.28 || s.avgLpRightPct >= 0.70);
}

class NoZoomClassifier {
    using Time = MotionPlan::Time;
    bool inSpan_ = false;
    Time spanStart_ = 0;
    Time spanEnd_ = 0;
    int totalFrames_ = 0;
    int innerFrames_ = 0;
    int activeFrames_ = 0;
    double lpSum_ = 0.0;
    std::vector<MotionPlan::Range> videoZones_;

    void closeSpan() {
        if (!inSpan_) return;
        const NoZoomSpanStats stats{
            innerFrames_ > 0 ? double(activeFrames_) / double(innerFrames_) : 0.0,
            innerFrames_ > 0 ? lpSum_ / double(innerFrames_) : 0.0,
            innerFrames_,
            spanEnd_ - spanStart_
        };
        if (isVideoNoZoomSpan(stats))
            videoZones_.push_back({spanStart_, spanEnd_});
        inSpan_ = false;
        totalFrames_ = innerFrames_ = activeFrames_ = 0;
        lpSum_ = 0.0;
    }
public:
    void observe(bool isNoZoom, bool isBlackRight, double lpFullRightPct, double epOutPct, Time t) {
        if (isNoZoom && !isBlackRight) {
            if (!inSpan_) {
                inSpan_ = true;
                spanStart_ = t;
                spanEnd_ = t;
                totalFrames_ = 0;
                innerFrames_ = 0;
                activeFrames_ = 0;
                lpSum_ = 0.0;
            }
            spanEnd_ = t;
            ++totalFrames_;
            if (totalFrames_ > 3) {
                ++innerFrames_;
                if (lpFullRightPct >= 0.35 || epOutPct >= 0.25) ++activeFrames_;
                lpSum_ += lpFullRightPct;
            }
        } else {
            closeSpan();
        }
    }
    std::vector<MotionPlan::Range> finish() {
        closeSpan();
        return videoZones_;
    }
};
}
