#pragma once
#include "cornerpanel.h"
#include "motionplan.h"

// Only downweight a small, repeatedly observed inset for event detection.
// Never modify the pixels used for encoding. Larger layouts, uncertain
// boundaries and any explicit user ROI are handled by the normal detector.
namespace ASEScreen {
class PanelTracker {
    Panel previous_;
    MotionPlan::Time since_=0;
    std::vector<unsigned char> gray_;
public:
    Panel observe(const unsigned char* bgr,std::size_t stride,int w,int h,MotionPlan::Time t) {
        if(w<160 || h<90 || !bgr || stride<std::size_t(w)*3) return {};
        gray_.resize(std::size_t(w)*h);
        for(int y=0;y<h;++y) {
            const auto* p=bgr+stride*y;
            for(int x=0;x<w;++x,p+=3)
                gray_[std::size_t(y)*w+x]=static_cast<unsigned char>((29*p[0]+150*p[1]+77*p[2]+128)>>8);
        }
        auto panel=cornerPanel(gray_.data(),w,w,h);
        if(panel.width*panel.height>w*h/20 || panel.width>panel.height)panel={};
        if(panel.x!=previous_.x || panel.y!=previous_.y ||
           panel.width!=previous_.width || panel.height!=previous_.height) {
            previous_=panel;
            since_=t;
        }
        return t-since_>=500000 ? panel : Panel{};
    }
};
}
