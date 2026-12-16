#include "screenanalysis.h"
#include <iostream>
#include <opencv2/imgcodecs.hpp>

static bool passed=true;
static void check(bool ok,const char* text){if(!ok){std::cerr<<text<<"\n";passed=false;}}
static cv::Mat speaker(){
    cv::Mat p(540,320,CV_8UC3,cv::Scalar(180,198,215));
    cv::circle(p,{70,80},65,{100,100,100},5);
    cv::ellipse(p,{165,255},{75,105},0,0,360,{85,125,190},-1);
    cv::rectangle(p,{35,370,250,170},{60,85,110},-1);
    cv::line(p,{138,230},{150,230},{30,35,40},3);
    return p;
}
static cv::Mat slide(int shift,int bg,bool changed=false){
    cv::Mat a(540,640,CV_8UC3,cv::Scalar(bg,bg,bg));
    cv::putText(a,changed?"Important 17":"Important 12",{45+shift,125},cv::FONT_HERSHEY_SIMPLEX,1.3,{245,245,245},2,cv::LINE_8);
    cv::putText(a,"Keep this text",{45+shift,215},cv::FONT_HERSHEY_SIMPLEX,1.3,{245,245,245},2,cv::LINE_8);
    cv::putText(a,"Screen capture",{45+shift,305},cv::FONT_HERSHEY_SIMPLEX,1.3,{245,245,245},2,cv::LINE_8);
    return a;
}
int main(int argc,char** argv){
    if(argc==3){
        const auto a=ASEScreen::TextPattern::from(cv::imread(argv[1])),b=ASEScreen::TextPattern::from(cv::imread(argv[2]));
        std::cout<<a.valid()<<" "<<b.valid()<<" "<<a.same(b)<<" letters "<<a.letters()<<","<<b.letters()<<" lines "<<a.lines()<<","<<b.lines()<<"\n";
        return 0;
    }
    using namespace ASEScreen;
    try{
        const auto first=TextPattern::from(slide(0,20));
        const auto shifted=TextPattern::from(slide(32,45));
        const auto altered=TextPattern::from(slide(32,45,true));
        std::cout<<"text components "<<first.letters()<<","<<shifted.letters()<<","<<altered.letters()
                 <<" coverage "<<first.coverage()<<","<<shifted.coverage()<<","<<altered.coverage()
                 <<" lines "<<first.lines()<<","<<shifted.lines()<<","<<altered.lines()<<"\n";
        check(first.valid()&&shifted.valid()&&altered.valid(),"text patterns not detected");
        check(first.same(shifted),"unchanged moved text over changed background");
        check(!first.same(altered),"changed numeral was suppressed");
        PresenterWindow locator;
        auto p=speaker();
        cv::Mat initial(540,960,CV_8UC3,cv::Scalar(10,10,10));
        p.copyTo(initial(cv::Rect(640,0,320,540)));
        locator.remember(initial,{640,0,320,540});
        cv::Mat inset;cv::resize(p,inset,{104,156});
        // All four corners and a window away from the screen edges.
        for(auto point:{cv::Point(0,0),cv::Point(856,0),cv::Point(0,384),cv::Point(856,384),cv::Point(380,190)}){
            cv::Mat desktop(540,960,CV_8UC3,cv::Scalar(18,18,18));
            cv::rectangle(desktop,{140,20,650,95},{70,80,90},-1);
            const cv::Rect expected(point,inset.size());inset.copyTo(desktop(expected));
            locator.clearPosition();
            locator.remember(initial,{640,0,320,540});
            cv::Rect found;
            for(int i=0;i<5&&!found.area();++i)found=locator.locate(desktop,i*500000);
            const double iou=double((found&expected).area())/std::max(1,(found|expected).area());
            std::cout<<"speaker inset overlap "<<iou<<" at "<<point.x<<","<<point.y<<"\n";
            check(iou>.80,"relocated presenter not found");
            // Do not let a tracked window shrink to a still patch when
            // the speaker moves inside the same outer rectangle.
            for(int i=1;i<=12;++i){
                auto moving=inset.clone();
                cv::circle(moving,{45+i%12,80},9,{35,80,170},-1);
                moving.copyTo(desktop(expected));
                const auto next=locator.locate(desktop,2500000+i*100000);
                const double overlap=double((next&expected).area())/std::max(1,(next|expected).area());
                check(overlap>.80,"camera boundary lost during presenter movement");
            }
        }
        // A different textured window cannot be masked just because it is rectangular.
        cv::Mat other(540,960,CV_8UC3,cv::Scalar(18,18,18));
        cv::rectangle(other,{856,384,104,156},{240,30,30},-1);
        locator.clearPosition();
        check(locator.locate(other,0).empty(),"unrelated window masked");
        AnalysisRegions regions;regions.referenceSize=QSize(960,540);
        regions.includes={QRect(0,0,640,540)};regions.exclusions={QRect(640,0,320,540)};
        MotionMap::Review review;review.frameSize=QSize(960,540);
        Analysis analysis(12000000,review.frameSize,regions,review,650000,16,{0,4000000,8000000});
        int count=0;
        for(int i=0;i<120;++i){
            cv::Mat full(540,960,CV_8UC3);
            // Static presentations; a moving right pane never drives capture.
            auto a=slide(0,20+(i/40)*35,i>=40);
            if(i>=80)cv::putText(a,"Third slide",{45,420},cv::FONT_HERSHEY_SIMPLEX,1.3,{245,245,245},2);
            a.copyTo(full(cv::Rect(0,0,640,540)));p.copyTo(full(cv::Rect(640,0,320,540)));
            cv::circle(full,{800+i%50,280},22,{0,120,255},-1);
            count+=analysis.observe(full,i*100000);
        }
        std::cout<<"quiet captures "<<count<<"\n";
        // Same text with a different smooth background may be eliminated.
        check(count>=2&&count<=4,"quiet slides expanded into motion");
        check(analysis.finish().empty(),"excluded presenter triggered continuous video");
        if(passed)std::cout<<"Hybrid text, quiet slides and camera relocation PASS\n";
        return passed?0:1;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
