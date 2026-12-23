#pragma once
#include "motionplan.h"
#include <map>
#include <set>

namespace SmartPlan {
using MotionPlan::Time;
using MotionPlan::Range;
struct Packet { Time pts, dts, duration; bool idr; };
struct Entry { Time pts, dts, duration; int slide; bool copy; };
struct Output { std::vector<Entry> entries; std::vector<Range> copied; };
// Preserve original decode timestamps. For sparse stills, pair display-order
// PTS with the decode-order DTS slot at the same rank in the original GOPs.
inline Output build(const std::vector<Packet>& packets, Time end,
                    std::vector<Range> keep, std::map<Time,int> slides, Time repeat,
                    bool containedOnly=false) {
    if (packets.empty() || !packets.front().idr || packets.front().pts!=0 ||
        end<=0 || repeat<0) throw std::invalid_argument("Invalid initial video clock");
    keep=MotionPlan::normalize(std::move(keep),end);
    std::vector<size_t> keys{0};
    for(size_t i=0;i<packets.size();++i) {
        const auto p=packets[i];
        if(p.pts<0 || p.pts>=end || p.dts>p.pts || p.duration<=0 ||
           (i && p.dts<=packets[i-1].dts))
            throw std::invalid_argument("Invalid video timestamps");
        if(i && p.idr) keys.push_back(i);
    }
    keys.push_back(packets.size());
    struct Gop { size_t begin,end; Time start,stop; bool copy; };
    std::vector<Gop> gops;
    std::vector<Time> display;
    display.reserve(packets.size());
    size_t r=0;
    for(size_t k=0;k+1<keys.size();++k) {
        const size_t a=keys[k],z=keys[k+1];
        const Time start=packets[a].pts,stop=z==packets.size()?end:packets[z].pts;
        if(start>=stop) throw std::invalid_argument("Non-increasing IDR times");
        for(size_t i=a;i<z;++i) {
            if(packets[i].pts<start || packets[i].pts>=stop)
                throw std::invalid_argument("Open or overlapping GOP");
            display.push_back(packets[i].pts);
        }
        std::sort(display.begin()+a,display.end());
        if(std::adjacent_find(display.begin()+a,display.end())!=display.end())
            throw std::invalid_argument("Duplicate presentation time");
        for(size_t i=a;i<z;++i)
            if(display[i]<packets[i].dts)
                throw std::invalid_argument("No safe decode timestamp slot");
        while(r<keep.size() && keep[r].end<=start) ++r;
        // The screen plan already has every live frame. Copy only whole GOPs
        // inside a stream, so an adjacent presenter cannot leak into a slide.
        const bool copy=containedOnly
            ? (r<keep.size() && keep[r].start<=start && keep[r].end>=stop)
            : ((r<keep.size() && keep[r].start<stop) || slides.upper_bound(start)==slides.begin());
        gops.push_back({a,z,start,stop,copy});
    }
    Output out;
    for(size_t k=0;k<gops.size();) {
        const auto g=gops[k];
        size_t next=k+1;
        while(next<gops.size() && gops[next].copy==g.copy) ++next;
        const auto last=gops[next-1];
        if(g.copy) {
            out.copied.push_back({g.start,last.stop});
            for(size_t i=g.begin;i<last.end;++i) {
                auto p=packets[i];
                out.entries.push_back({p.pts,p.dts,p.duration,-1,true});
            }
        } else {
            // Always retain the first AND last original display-time slot.
            std::set<Time> times{g.start,display[last.end-1]};
            for(auto it=slides.upper_bound(g.start);it!=slides.end()&&it->first<last.stop;++it)
                times.insert(it->first);
            if(repeat>0) for(Time t=g.start;repeat<last.stop-t;) {
                t+=repeat;times.insert(t);
            }
            std::set<size_t> indices;
            for(Time t:times) {
                auto it=std::lower_bound(display.begin()+g.begin,display.begin()+last.end,t);
                if(it!=display.begin()+last.end) indices.insert(size_t(it-display.begin()));
            }
            for(size_t i:indices) {
                const auto it=slides.upper_bound(display[i]);
                if(it==slides.begin()) throw std::logic_error("No still for static interval");
                out.entries.push_back({display[i],packets[i].dts,packets[i].duration,
                                       std::prev(it)->second,false});
            }
        }
        k=next;
    }
    for(size_t i=0;i+1<out.entries.size();++i) {
        auto& e=out.entries[i];const Time delta=out.entries[i+1].dts-e.dts;
        if(delta<=0) throw std::logic_error("Invalid output decode order");
        if(!e.copy) e.duration=delta;
    }
    if(out.entries.empty()) throw std::logic_error("Empty output");
    return out;
}

// Segment classification matching ase_smartcopy_v3.py Stage 2:
// EncodeStaticHold / EncodeVideoBridge (head & tail) / StreamCopyCore ([first_I..last_I]).
enum class SegmentMode { EncodeStaticHold, EncodeVideoBridge, StreamCopyCore };
struct Segment { SegmentMode mode; Time start; Time end; size_t packets; };

inline std::vector<Segment> describeSegments(const Output& out, Time end,
                                             const std::vector<Range>& videoZones = {}) {
    std::vector<Segment> segments;
    if (out.entries.empty()) return segments;
    const auto normalized = MotionPlan::normalize(videoZones, end);
    auto inVideo = [&](Time pts) {
        for (const auto& z : normalized)
            if (pts >= z.start && pts < z.end) return true;
        return false;
    };
    for (size_t i = 0; i < out.entries.size();) {
        const auto& first = out.entries[i];
        const SegmentMode mode = first.copy
            ? SegmentMode::StreamCopyCore
            : (inVideo(first.pts) ? SegmentMode::EncodeVideoBridge : SegmentMode::EncodeStaticHold);
        size_t j = i + 1;
        while (j < out.entries.size()) {
            const auto& e = out.entries[j];
            const SegmentMode m = e.copy
                ? SegmentMode::StreamCopyCore
                : (inVideo(e.pts) ? SegmentMode::EncodeVideoBridge : SegmentMode::EncodeStaticHold);
            if (m != mode) break;
            ++j;
        }
        const Time stop = j < out.entries.size() ? out.entries[j].pts : end;
        segments.push_back({mode, first.pts, stop, j - i});
        i = j;
    }
    return segments;
}

// Verifies strictly monotonic DTS and a positive trailing sample duration inside [0, end].
inline bool verifyPlanClock(const Output& out, Time end) {
    if (out.entries.empty() || end <= 0) return false;
    for (size_t i = 0; i < out.entries.size(); ++i) {
        const auto& e = out.entries[i];
        if (e.duration <= 0 || e.dts > e.pts) return false;
        if (i > 0 && e.dts <= out.entries[i - 1].dts) return false;
    }
    const auto& last = out.entries.back();
    const Time tailDur = (last.duration > end || end - last.duration + out.entries.front().dts != last.dts)
        ? (end - last.pts)
        : last.duration;
    return tailDur > 0;
}
}
