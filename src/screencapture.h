#pragma once
#include "captureplan.h"
#include "motionmap.h"
#include "screenactivity.h"
#include "paneltracker.h"
#include "hardwaredecoder.h"

// Plan against decoded source frames, independently of slide extraction,
// deduplication, ML and manual deletion of JPEGs. The second pass uses the
// identical presentation timestamps, and never seeks to approximate keyframes.
struct ScreenCapture {
    using Time = MotionPlan::Time;
    std::vector<MotionPlan::Range> keep,live;
    std::vector<CapturePlan::Frame> frames;
    MotionMap::Review review;
    QJsonObject identity;
    QSize size;
    qint64 duration=0;
    bool trimmed=false, stopped=false;
    qint64 insetFrames=0;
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
        ASEScreen::Detector detector(duration);
        ASEScreen::PanelTracker tracker;
        AnalysisRegions mapped,geometry;
        geometry.referenceSize=size;
        std::vector<cv::Rect> masks;
        std::vector<bool> active(review.freezes.size(),false);
        bool ok=decoder.scanMotionFrames([&](const cv::Mat& image,qint64 t){
            if(progress && !progress(.32*double(t)/duration)){stopped=true;return false;}
            if(observed.empty()){
                const QSize target(image.cols,image.rows);
                mapped=regions.toFrameSize(target);
                for(const auto& freeze:review.freezes) {
                    const QRect r=geometry.scaledRect(freeze.rect,target);
                    masks.emplace_back(r.x(),r.y(),r.width(),r.height());
                }
            }
            cv::Mat view=image;
            bool boundary=false;
            if(review.freezeEnabled){
                for(size_t i=0;i<review.freezes.size();++i){
                    const auto range=review.freezes[i].range;
                    const bool enabled=t>=range.start && t<range.end;
                    if(enabled!=active[i]){active[i]=enabled;boundary=true;}
                    if(enabled) {
                        if(view.data==image.data)view=image.clone();
                        view(masks[i]).setTo(cv::Scalar::all(0));
                    }
                }
            }
            if(mapped.active())view=mapped.comparisonImage(view);
            else if(review.automatic && !review.freezeEnabled) {
                auto p=tracker.observe(image.data,image.step[0],image.cols,image.rows,t);
                if(p.width) {
                    view=image.clone();
                    view(cv::Rect(p.x,p.y,p.width,p.height)).setTo(cv::Scalar::all(0));
                    ++insetFrames;
                }
            }
            bool changed=detector.observe(view.data,view.step[0],view.cols,view.rows,t);
            observed.push_back({t,changed||boundary});
            return true;
        },960);
        if(!ok) throw std::runtime_error(decoder.getLastError());
        live=review.automatic ? detector.finish() : review.motion;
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

    bool saveAnalysis(const QString& path,const AnalysisRegions& regions) const {
        return MotionMap::Detail::write(path,{{"version",1},{"source",identity},
            {"analysisRegions",MotionMap::regionObject(regions)},{"reviewed",false},
            {"intervals",MotionMap::Detail::encodeRanges(live)},
            {"insetFrames",insetFrames},{"kept",MotionMap::Detail::encodeRanges(keep)},{"frames",qint64(frames.size())},
            {"origin",review.automatic?"automatic":"editor"}});
    }
};
