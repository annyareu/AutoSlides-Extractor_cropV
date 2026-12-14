#pragma once
#include "motionmap.h"
#include "screenactivity.h"
#include "paneltracker.h"

// The editor and the exporter must see the same pixels, including timed
// masks. A freeze boundary is itself a change, even on a static screen.
namespace ASEScreen {
class Analysis {
    const MotionMap::Review& review;
    AnalysisRegions regions, mapped, geometry;
    std::vector<cv::Rect> masks;
    std::vector<bool> active;
    bool initialized=false;
    PanelTracker tracker;
    Detector detector;
public:
    qint64 insetFrames=0;
    Analysis(qint64 duration, QSize size, const AnalysisRegions& areas,
             const MotionMap::Review& edits, qint64 minimum=defaultStillUs, int delta=16)
        : review(edits), regions(areas), active(edits.freezes.size(), false),
          detector(duration, minimum, delta) { geometry.referenceSize=size; }
    bool observe(const cv::Mat& image, qint64 t) {
        if(!initialized){
            initialized=true;
            const QSize target(image.cols,image.rows);
            mapped=regions.toFrameSize(target);
            for(const auto& freeze:review.freezes) {
                const QRect r=geometry.scaledRect(freeze.rect,target);
                masks.emplace_back(r.x(),r.y(),r.width(),r.height());
            }
        }
        cv::Mat view=image;
        bool boundary=false;
        bool manualMask=false;
        if(review.freezeEnabled){
            for(size_t i=0;i<review.freezes.size();++i){
                const auto range=review.freezes[i].range;
                const bool enabled=t>=range.start && t<range.end;
                if(enabled!=active[i]){active[i]=enabled;boundary=true;}
                if(enabled) {
                    manualMask=true;
                    if(view.data==image.data)view=image.clone();
                    view(masks[i]).setTo(cv::Scalar::all(0));
                }
            }
        }
        if(mapped.active())view=mapped.comparisonImage(view);
        else if(review.automatic && !manualMask) {
            auto p=tracker.observe(image.data,image.step[0],image.cols,image.rows,t);
            if(p.width) {
                view=image.clone();
                view(cv::Rect(p.x,p.y,p.width,p.height)).setTo(cv::Scalar::all(0));
                ++insetFrames;
            }
        }
        const bool changed=detector.observe(view.data,view.step[0],view.cols,view.rows,t);
        return changed || boundary;
    }
    std::vector<MotionPlan::Range> finish() { return detector.finish(); }
};
}
