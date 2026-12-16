#pragma once
#include "motionmap.h"
#include "screenactivity.h"
#include "paneltracker.h"
#include "streamactivity.h"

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
    StreamActivity stream;
    qint64 nextEvent=0;
    cv::Mat roiMask;
    bool wideRight=false, desktop=false;
    int splitX=0;
    // A wide, tall edge near a previously selected presenter box. Require
    // evidence from many rows so a menu or a line of text is not a layout.
    static bool splitEdge(const cv::Mat& image,int x) {
        if(x<4 || x+4>=image.cols)return false;
        int strong=0,n=0;
        for(int y=4;y<image.rows-4;y+=4) {
            auto a=image.at<cv::Vec3b>(y,x-3),b=image.at<cv::Vec3b>(y,x+3);
            int d=0;for(int c=0;c<3;++c)d=std::max(d,std::abs(int(a[c])-b[c]));
            strong+=d>=24;++n;
        }
        return n>0 && strong*100>=n*52;
    }
public:
    qint64 insetFrames=0;
    Analysis(qint64 duration, QSize size, const AnalysisRegions& areas,
             const MotionMap::Review& edits, qint64 minimum=650000, int delta=16)
        : review(edits), regions(areas), active(edits.freezes.size(), false),
          detector(duration, minimum, delta), stream(duration,minimum,delta) { geometry.referenceSize=size; }
    bool observe(const cv::Mat& image, qint64 t) {
        if(!initialized){
            initialized=true;
            const QSize target(image.cols,image.rows);
            mapped=regions.toFrameSize(target);
            if(mapped.active()) {
                roiMask=mapped.inclusionMask(target,QRect(QPoint(0,0),target));
                if(mapped.exclusions.size()==1 && mapped.includes.size()<=1){
                    const auto r=mapped.exclusions.front();
                    const auto left=mapped.includes.isEmpty()?QRect(0,0,r.x(),target.height()):mapped.includes.front();
                    splitX=r.x();
                    wideRight=r.right()>=target.width()-4 && r.height()*10>=target.height()*9
                        && splitX*100>=target.width()*55 && splitX*100<=target.width()*85
                        && left.left()<=4 && left.height()*10>=target.height()*9
                        && std::abs(left.right()+1-splitX)<=target.width()/20;
                }
            }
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
        // User-selected areas are authoritative. For the common two-pane
        // webinar layout, reopen the screen only when a distinct small inset
        // appears inside the former speaker pane and its full-height edge
        // has disappeared. Arbitrary custom masks never expand.
        Panel p;
        if(review.automatic && !manualMask && (!mapped.active() || wideRight))
            p=tracker.observe(image.data,image.step[0],image.cols,image.rows,t);
        if(wideRight && !manualMask && review.automatic){
            const bool edge=splitEdge(image,splitX);
            if(edge)desktop=false;
            else if(p.width && p.x>=splitX && p.height<image.rows/2)desktop=true;
        }
        if(mapped.active() && !desktop) {
            if(view.data==image.data)view=image.clone();
            view.setTo(cv::Scalar::all(0),roiMask==0);
        } else if(p.width) {
            if(view.data==image.data)view=image.clone();
            view(cv::Rect(p.x,p.y,p.width,p.height)).setTo(cv::Scalar::all(0));
            ++insetFrames;
        }
        stream.observe(view.data,view.step[0],view.cols,view.rows,t);
        // Keep isolated changes immediately. During rapid screen interactions
        // use the newest meaningful state at intervals of at least 0.3 s.
        // Continuous video is separately kept at its original frame rate.
        if(!boundary && t<nextEvent)return false;
        const bool changed=detector.observe(view.data,view.step[0],view.cols,view.rows,t);
        if(changed || boundary)nextEvent=t+300000;
        return changed || boundary;
    }
    std::vector<MotionPlan::Range> finish() { return stream.finish(); }
};
}
