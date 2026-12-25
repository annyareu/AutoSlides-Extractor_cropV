#pragma once
#include <utility>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace ASEDecode {
// MP4/MOV AVCC/HVCC packet framing must be checked before KEY filtering:
// a malformed IDR can lose its KEY flag in the demuxer's parser.
inline bool validLengthPrefixedNals(const uint8_t* data,std::size_t size,unsigned lengthBytes) {
    if(!data||size==0||lengthBytes<1||lengthBytes>4)return false;
    std::size_t offset=0;
    while(offset<size){
        if(size-offset<lengthBytes)return false;
        uint32_t length=0;
        for(unsigned i=0;i<lengthBytes;++i)length=(length<<8)|data[offset++];
        if(!length||length>size-offset)return false;
        offset+=length;
    }
    return true;
}
struct Issue { double start=0, end=0; std::string reason; bool recovered=false; };
// Selected packet timestamps are an independent expectation: a decoder can
// return success yet discard a frame. Only a later valid frame closes a hole.
class Coverage {
public:
    explicit Coverage(double origin):origin_(origin),last_(origin){}
    void expect(double t) {
        if(!std::isfinite(t)) {fault(last_,"Selected packet has no timestamp");return;}
        pending_.push_back(t);
    }
    void fault(double t,const std::string& reason) {
        t=std::isfinite(t)?std::max(origin_,t):last_;
        if(!active_) {begin_=t;reason_=reason;active_=true;}
        else {begin_=std::min(begin_,t);if(reason_.find(reason)==std::string::npos)reason_+="; "+reason;}
    }
    void losePending(const std::string& reason) {
        if(pending_.empty())fault(last_,reason);
        else fault(*std::min_element(pending_.begin(),pending_.end()),reason);
        pending_.clear();
    }
    bool observe(double t) {
        constexpr double epsilon=0.001;
        if(!std::isfinite(t)||(seen_&&t<=last_)) {fault(last_,"Non-increasing/missing frame timestamp");return false;}
        auto it=pending_.begin();
        while(it!=pending_.end()) {
            if(*it<t-epsilon) {fault(*it,"Selected frame missing from decoder output");it=pending_.erase(it);}
            else if(std::abs(*it-t)<=epsilon)it=pending_.erase(it);
            else ++it;
        }
        if(active_&&t>begin_+epsilon)close(t,true);
        last_=t;seen_=true;return true;
    }
    void finish(double end,bool eof) {
        if(!pending_.empty())losePending("Selected frame missing at end of decode");
        if(!eof)fault(last_,"Demux or decoder did not reach normal EOF");
        if(!seen_)fault(origin_,"No valid frame decoded");
        if(active_)close(std::max(end,begin_+0.001),false);
    }
    bool active()const{return active_;}
    bool incomplete()const{return std::any_of(issues_.begin(),issues_.end(),[](const auto& i){return !i.recovered;});}
    const std::vector<Issue>& issues()const{return issues_;}
private:
    void close(double end,bool recovered) {
        Issue i{begin_,end,reason_,recovered};
        if(!issues_.empty()&&i.start<=issues_.back().end) {
            auto& prev=issues_.back();prev.end=std::max(prev.end,i.end);prev.start=std::min(prev.start,i.start);
            prev.recovered=prev.recovered&&i.recovered;
            if(prev.reason.find(i.reason)==std::string::npos)prev.reason+="; "+i.reason;
        }else issues_.push_back(std::move(i));
        active_=false;reason_.clear();
    }
    double origin_,last_,begin_=0;
    bool seen_=false,active_=false;
    std::string reason_;
    std::vector<double> pending_;
    std::vector<Issue> issues_;
};

inline std::vector<int64_t> normalizeExpectedTimestamps(std::vector<int64_t> timestamps,int64_t spanUs) {
    timestamps.erase(std::remove_if(timestamps.begin(),timestamps.end(),
        [spanUs](int64_t t){return t<0||(spanUs>0&&t>=spanUs);}),timestamps.end());
    std::sort(timestamps.begin(),timestamps.end());
    timestamps.erase(std::unique(timestamps.begin(),timestamps.end()),timestamps.end());
    return timestamps;
}
// Matches decoded microsecond timestamps against sorted unique packet timestamps.
// Tolerates small rounding / B-frame reorder / VFR duplicate differences and
// reports unmatched expected timestamps so callers can retain them conservatively
// instead of aborting on harmless container/tail drift.
class TimestampMatcher {
public:
    explicit TimestampMatcher(std::vector<int64_t> expectedUs,int64_t toleranceUs=2000)
        :expected_(std::move(expectedUs)),tolerance_(toleranceUs){}
    bool observe(int64_t t,std::vector<int64_t>* skippedOut=nullptr) {
        while(index_<expected_.size()&&expected_[index_]<t-tolerance_) {
            if(skippedOut)skippedOut->push_back(expected_[index_]);
            ++index_;
        }
        if(index_<expected_.size()&&std::abs(expected_[index_]-t)<=tolerance_) {
            ++index_;++matched_;return true;
        }
        return false;
    }
    void finish(std::vector<int64_t>* skippedOut=nullptr) {
        while(index_<expected_.size()) {
            if(skippedOut)skippedOut->push_back(expected_[index_]);
            ++index_;
        }
    }
    std::size_t expectedCount()const{return expected_.size();}
    std::size_t matchedCount()const{return matched_;}
    const std::vector<int64_t>& expected()const{return expected_;}
private:
    std::vector<int64_t> expected_;
    int64_t tolerance_;
    std::size_t index_=0;
    std::size_t matched_=0;
};
}
