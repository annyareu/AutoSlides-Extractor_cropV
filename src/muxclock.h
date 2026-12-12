#pragma once
#include <numeric>
#include <limits>
#include <cstdint>
extern "C" {
#include <libavformat/avformat.h>
}
// Keep MP4 edit-list boundaries exactly representable in both audio and video
// clocks. The default 1000-tick movie clock rounds non-ms AAC priming/edit ends.
inline int exactMovieClock(const AVFormatContext* f) {
    int64_t scale=1000;
    for(unsigned i=0;i<f->nb_streams;++i){
        auto t=f->streams[i]->time_base;
        if(t.den<=0)continue;
        const int64_t d=t.den/std::gcd(t.num,t.den);
        const int64_t next=(scale/std::gcd(scale,d))*d;
        if(next>std::numeric_limits<int>::max())return 0;
        scale=next;
    }
    return int(scale);
}
