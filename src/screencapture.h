#pragma once
#include "captureplan.h"
#include "motionmap.h"
#include "screenanalysis.h"
#include "hardwaredecoder.h"
#include "timelinemetadata.h"

// Plan against decoded source frames, independently of slide extraction,
// deduplication, ML and manual deletion of JPEGs. The second pass uses the
// identical presentation timestamps, and never seeks to approximate keyframes.
struct ScreenCapture {
    using Time = MotionPlan::Time;
    std::vector<MotionPlan::Range> keep,live,streams,copied;
    std::vector<CapturePlan::Frame> frames;
    MotionMap::Review review;
    QJsonObject identity;
    QSize size;
    qint64 duration=0;
    bool trimmed=false, stopped=false;
    qint64 insetFrames=0;
    qint64 copiedFrames=0,baseEvents=0,detailedEvents=0,textSuppressed=0;
    double fps=0;

    template<class Progress>
    void analyze(const QString& source,const QString& folder,bool useEdits,
                 int repeatSeconds,const Progress& progress) {
        HardwareDecoder decoder;
        if(!decoder.openVideo(source.toUtf8().toStdString(),false,false) ||
           !decoder.motionVideoSpan(duration))
            throw std::runtime_error("Screen capture requires a readable video with a known presentation clock");
        const auto info=decoder.getVideoInfo();
        size=QSize(info.width,info.height);
        fps=info.frameRate;
        if(size.isEmpty() || (size.width()%2) || (size.height()%2))
            throw std::runtime_error("Screen capture needs even source dimensions for H.264");
        identity=MotionMap::identity(source,duration);
        AnalysisRegions regions;
        if(!AnalysisRegions::load(folder,regions))
            throw std::runtime_error("Invalid analysis-regions.json");
        if(useEdits) {
            const QString path=MotionMap::preferredReview(source,folder);
            review=MotionMap::loadReview(path,identity);
            if(!review.frameSize.isEmpty() && review.frameSize!=size)
                throw std::runtime_error("Video dimensions differ from the saved edits");
        }
        keep=MotionMap::keptRanges(review,duration);
        if(keep.empty()) throw std::runtime_error("No video selected");
        trimmed=CapturePlan::length(keep)!=duration;
        std::vector<CapturePlan::Observation> observed;
        // The unchanged extraction pass has already located the slides.
        // Use its immutable timing events, independent of later JPEG deletion,
        // crop, deduplication and review. Their clock is the source clock.
        TimelineData slides;
        std::vector<Time> baseline;
        if(TimelineMetadata::load(folder,slides)){
            for(const auto& e:slides.events){
                const double relative=e.changeAt-slides.sourceStartTime;
                if(std::isfinite(relative)&&relative>=-.000001&&relative<double(duration)/1000000.)
                    baseline.push_back(std::max<Time>(0,std::llround(relative*1000000)));
            }
            std::sort(baseline.begin(),baseline.end());
            baseline.erase(std::unique(baseline.begin(),baseline.end()),baseline.end());
        }
        ASEScreen::Analysis analysis(duration,size,regions,review,650000,16,std::move(baseline));
        bool ok=decoder.scanMotionFrames([&](const cv::Mat& image,qint64 t){
            if(progress && !progress(.32*double(t)/duration)){stopped=true;return false;}
            const bool changed=analysis.observe(image,t);
            observed.push_back({t,changed,analysis.quickEvent});
            return true;
        },960);
        if(!ok) throw std::runtime_error(decoder.getLastError());
        insetFrames=analysis.insetFrames;
        baseEvents=analysis.baseEvents;detailedEvents=analysis.detailedEvents;textSuppressed=analysis.textSuppressed;
        // A burst can only be recognized after several changes. Preserve its
        // earlier cheap observations retrospectively; never shift its start
        // to the moment the rule was satisfied.
        for(auto& o:observed)if(o.quick&&analysis.refineAt(o.pts))o.changed=true;
        if(review.automatic){streams=analysis.finish();live=streams;}
        else live=review.motion;
        frames=CapturePlan::select(observed,keep,live,Time(repeatSeconds)*1000000);
        if(frames.empty())throw std::runtime_error("No screen frames to encode");
    }

    template<class Encode,class Progress>
    void render(const QString& source,const Encode& encode,const Progress& progress) {
        HardwareDecoder decoder;
        if(!decoder.openVideo(source.toUtf8().toStdString(),false,false))
            throw std::runtime_error(decoder.getLastError());
        size_t index=0;
        std::vector<cv::Mat> patches(review.freezes.size());
        const bool ok=decoder.scanMotionFrames([&](const cv::Mat& image,qint64 t){
            if(progress && !progress(.32+.56*double(t)/duration)){stopped=true;return false;}
            if(image.cols!=size.width() || image.rows!=size.height())
                throw std::runtime_error("Source dimensions changed during capture");
            bool selected=index<frames.size() && frames[index].source==t;
            cv::Mat canvas=image;
            if(review.freezeEnabled){
                for(size_t i=0;i<review.freezes.size();++i){
                    const auto& freeze=review.freezes[i];
                    if(t>=freeze.range.end){patches[i].release();continue;}
                    if(t<freeze.range.start)continue;
                    const auto& r=freeze.rect;
                    const cv::Rect rect(r.x(),r.y(),r.width(),r.height());
                    if(patches[i].empty())patches[i]=image(rect).clone();
                    if(selected){
                        if(canvas.data==image.data)canvas=image.clone();
                        patches[i].copyTo(canvas(rect));
                    }
                }
            }
            if(selected)encode(canvas,index++);
            return true;
        },size.width());
        if(!ok)throw std::runtime_error(decoder.getLastError());
        if(index!=frames.size() || MotionMap::identity(source,duration)!=identity)
            throw std::runtime_error("Source or timestamps changed during screen capture");
    }

    bool saveAnalysis(const QString& path,const AnalysisRegions& regions,qint64 outputFrames=-1) const {
        const qint64 total=outputFrames<0?qint64(frames.size()):outputFrames;
        return MotionMap::Detail::write(path,{{"version",1},{"source",identity},
            {"analysisRegions",MotionMap::regionObject(regions.toFrameSize(size))},{"reviewed",false},
            {"freezeMasks",MotionMap::activeMasks(review)},
            {"intervals",MotionMap::Detail::encodeRanges(live)},
            {"streamIntervals",MotionMap::Detail::encodeRanges(streams)},
            {"copiedIntervals",MotionMap::Detail::encodeRanges(copied)},
            {"copiedFrames",copiedFrames},{"encodedFrames",total-copiedFrames},
            {"baseEvents",baseEvents},{"detailedEvents",detailedEvents},{"textSuppressed",textSuppressed},{"insetFrames",insetFrames},{"kept",MotionMap::Detail::encodeRanges(keep)},{"frames",total},
            {"origin",review.automatic?"automatic":"editor"}});
    }
};
