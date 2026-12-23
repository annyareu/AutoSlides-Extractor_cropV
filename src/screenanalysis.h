#pragma once
#include "motionmap.h"
#include "screenactivity.h"
#include "hybridcapture.h"
#include "streamactivity.h"
#include "presenterwindow.h"
#include "textpattern.h"
#include <memory>

// Existing slide timings are the main result in quiet sections. A cheap
// scan checks the selected pixels, opening detailed analysis for bursts,
// confirmed desktop layouts, and independently detected continuous video.
namespace ASEScreen {
class Analysis {
    using Time=MotionPlan::Time;
    const MotionMap::Review& review;
    AnalysisRegions regions,mapped,geometry;
    Time duration_;
    int delta_;
    std::vector<Time> baseline_;
    std::vector<MotionPlan::Range> baseBursts_;
    size_t baseIndex_=0;
    std::vector<cv::Rect> masks;
    std::vector<bool> active;
    bool initialized=false,desktop=false,widePane=false,smallPane=false;
    cv::Rect seedPane,tracked;
    cv::Mat roiMask;
    Time nextQuick_=0,nextEvent_=0,nextRemember_=0,missingSince_=-1;
    BurstGate gate,presentationGate;
    Detector quick;
    std::unique_ptr<Detector> detail;
    StreamActivity stream;
    PresenterWindow presenter;
    HsvBackgroundHist roomHist_;
    ZoomHysteresis roomHyst_;
    TextPattern previousText;
    bool stableText=false;
    bool edgeSeen=false;
    int splitX=0;
    static bool splitEdge(const cv::Mat& image,int x) {
        if(x<5 || x+5>=image.cols)return false;
        int strong=0,n=0;
        for(int y=4;y<image.rows-4;y+=4) {
            auto a=image.at<cv::Vec3b>(y,x-4),b=image.at<cv::Vec3b>(y,x+4);
            int d=0;for(int c=0;c<3;++c)d=std::max(d,std::abs(int(a[c])-b[c]));
            strong+=d>=24;++n;
        }
        return n>0 && strong*100>=n*52;
    }
    static cv::Rect rect(const QRect& r){return {r.x(),r.y(),r.width(),r.height()};}
public:
    qint64 insetFrames=0,baseEvents=0,detailedEvents=0,textSuppressed=0;
    bool quickEvent=false;
    Analysis(qint64 duration,QSize size,const AnalysisRegions& areas,
             const MotionMap::Review& edits,qint64 minimum=650000,int delta=16,
             std::vector<Time> baseline={})
        :review(edits),regions(areas),duration_(duration),delta_(delta),
         baseline_(std::move(baseline)),baseBursts_(baselineBursts(baseline_,duration)),
         active(edits.freezes.size(),false),gate(duration),
         presentationGate(duration,1600000,900000,5,1000000,450000),
         quick(duration,minimum,delta),
         stream(duration,minimum,delta){geometry.referenceSize=size;}
    bool observe(const cv::Mat& image,qint64 t){
        if(!initialized){
            initialized=true;
            const QSize target(image.cols,image.rows);
            mapped=regions.toFrameSize(target);
            if(mapped.active()){
                roiMask=mapped.inclusionMask(target,QRect(QPoint(0,0),target));
                if(mapped.exclusions.size()==1&&mapped.includes.size()<=1){
                    const auto r=mapped.exclusions.front();seedPane=rect(r);
                    const bool right=r.right()>=target.width()-4 && r.x()*100>=target.width()*55;
                    const bool left=r.left()<=4 && r.width()*100<=target.width()*45;
                    const int bound=right?r.x():r.right()+1;
                    const QRect other=right?QRect(0,0,bound,target.height()):
                        QRect(bound,0,target.width()-bound,target.height());
                    const bool same=mapped.includes.isEmpty() ||
                        (mapped.includes.front().intersected(other).width()*100>=other.width()*95
                         && mapped.includes.front().height()*100>=target.height()*95);
                    widePane=(right||left)&&same&&r.height()*10>=target.height()*9
                        && r.width()*100>=target.width()*15&&r.width()*100<=target.width()*45;
                    splitX=bound;
                    smallPane=r.width()*r.height()<=target.width()*target.height()/8
                        && (mapped.includes.isEmpty()||mapped.includes.front()==QRect(QPoint(0,0),target));
                    if(widePane||smallPane){
                        presenter.remember(image,seedPane);
                        roomHist_.seedFromFaceCenter(image.data,image.step[0],image.cols,image.rows,
                            seedPane.x+seedPane.width*0.5);
                    }
                    if(smallPane)presenter.initialPosition(seedPane);
                }
            }
            for(const auto& freeze:review.freezes)
                masks.push_back(rect(geometry.scaledRect(freeze.rect,target)));
        }
        cv::Mat view=image;
        bool boundary=false,manualMask=false;
        if(review.freezeEnabled){
            for(size_t i=0;i<review.freezes.size();++i){
                const auto range=review.freezes[i].range;
                const bool enabled=t>=range.start&&t<range.end;
                if(enabled!=active[i]){active[i]=enabled;boundary=true;}
                if(enabled){
                    manualMask=true;
                    if(view.data==image.data)view=image.clone();
                    view(masks[i]).setTo(cv::Scalar::all(0));
                }
            }
        }
        if((widePane||smallPane)&&!manualMask){
            const bool before=desktop;
            if(widePane){
                bool edge=false;
                for(int offset=-6;offset<=6;offset+=3)edge=edge||splitEdge(image,splitX+offset);
                if(edge&&presenter.resembles(image,seedPane,.48)){
                    edgeSeen=true;missingSince_=-1;desktop=false;tracked={};presenter.clearPosition();
                    if(t>=nextRemember_){presenter.remember(image,seedPane);nextRemember_=t+500000;}
                }else if(edgeSeen || desktop){
                    if(missingSince_<0)missingSince_=t;
                    if(t-missingSince_>=200000 && (!edge||desktop)){
                        tracked=presenter.locate(image,t);
                        // A located inset confirms the new layout. When the
                        // old full-height pane has genuinely disappeared,
                        // reopen the desktop even if the camera is absent.
                        if(tracked.area()||(!edge&&t-missingSince_>=700000))
                            desktop=true;
                    }
                }
            }else{
                const ZoomLayout rawLayout=roomHist_.hasSeed()
                    ? roomHist_.classify(image.data,image.step[0],image.cols,image.rows)
                    : ZoomLayout::SmallTopRight;
                const ZoomLayout layout=roomHyst_.update(rawLayout,false,0.0,t);
                // Do NOT mask a face inside an embedded video when virtual Zoom background is absent.
                tracked=(layout==ZoomLayout::NoZoom) ? cv::Rect{} : presenter.locate(image,t);
                desktop=true; // old small rectangle may now contain useful content
            }
            if(before!=desktop){boundary=true;stableText=false;previousText=TextPattern{};}
        }
        if(mapped.active()&&!desktop){
            if(view.data==image.data)view=image.clone();
            view.setTo(cv::Scalar::all(0),roiMask==0);
        }else if(tracked.area()&&!manualMask){
            if(view.data==image.data)view=image.clone();
            const auto r=tracked&cv::Rect(0,0,view.cols,view.rows);
            if(r.area()){view(r).setTo(cv::Scalar::all(0));++insetFrames;}
        }
        bool baseDue=false;
        while(baseIndex_<baseline_.size()&&baseline_[baseIndex_]<=t){
            baseDue=true;++baseIndex_;
        }
        const bool cheapDue=t>=nextQuick_||boundary;
        quickEvent=false;
        if(cheapDue){
            cv::Mat reduced;
            cv::resize(view,reduced,cv::Size(std::min(view.cols,320),std::min(view.rows,180)),0,0,cv::INTER_AREA);
            quickEvent=quick.observe(reduced.data,reduced.step[0],reduced.cols,reduced.rows,t);
            nextQuick_=t+150000;
        }
        // Only compare text on the slide layout, on actual change candidates.
        // Never let an unchanged title/subtitle suppress a playing video.
        const bool screenShare=widePane&&desktop;
        const bool presentation=widePane&&!desktop&&!baseline_.empty()&&!manualMask;
        const bool baselineSuspicious=inside(baseBursts_,t);
        TextPattern pattern;
        bool patternChecked=false,textChange=false;
        const bool textCandidate=baseDue||boundary||
            (cheapDue && (stream.denseNow()|| (quickEvent&&(!presentation||baselineSuspicious))));
        if(!screenShare && mapped.active() && !manualMask && textCandidate){
            pattern=TextPattern::from(view);patternChecked=true;
            stableText=previousText.same(pattern);
            // Compare against the last *retained* text. Updating the anchor
            // on a rejected change would hide a later real slide transition.
            textChange=previousText.valid()&&pattern.valid()&&!stableText;
            if(stableText){
                if(baseDue||quickEvent)++textSuppressed;
                baseDue=false;quickEvent=false;
            }
        }else if(screenShare||manualMask)stableText=false;
        // While the original split presentation is intact, its established
        // slide detector controls the quiet sections. Fine pixel changes
        // alone must not overrule it (e.g. moving decorative backgrounds).
        if(quickEvent&&t>0){
            if(presentation){if(baselineSuspicious)presentationGate.event(t);}
            else gate.event(t);
        }
        if(presentation&&!baselineSuspicious)quickEvent=false;
        const bool inspect=baseline_.empty()||screenShare||manualMask||
            (presentation?presentationGate.active(t):gate.active(t));
        if(presentation&&!presentationGate.active(t))textChange=false;
        bool changed=false;
        if(inspect){
            if(!detail) {
                detail=std::make_unique<Detector>(duration_,650000,delta_);
                nextEvent_=t;
            }
            if(boundary||t>=nextEvent_){
                changed=detail->observe(view.data,view.step[0],view.cols,view.rows,t);
                if(changed||boundary)nextEvent_=t+defaultScreenCadenceUs;
                if(stableText)changed=false;
            }
        }else detail.reset();
        stream.observe(view.data,view.step[0],view.cols,view.rows,t,stableText);
        if(baseDue)++baseEvents;
        if(changed||textChange)++detailedEvents;
        const bool kept=baseDue||changed||boundary||textChange||t==0;
        if(kept && patternChecked)previousText=pattern;
        return kept;
    }
    std::vector<MotionPlan::Range> finish(){return stream.finish();}
    bool refineAt(Time t)const{return inside(gate.ranges(),t)||inside(presentationGate.ranges(),t);}
};
}
