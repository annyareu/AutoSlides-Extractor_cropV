#pragma once
#include "paneltracker.h"
#include <opencv2/imgproc.hpp>

// Follow the *selected window*, not a person. Match its visible appearance
// and rectangular boundary. A face or video elsewhere is insufficient to
// authorize an exclusion.
namespace ASEScreen {
class PresenterWindow {
    cv::Mat reference_,latest_;
    cv::Rect last_;
    PanelTracker corner_;
    MotionPlan::Time nextSearch_=0,nextUpdate_=0,nextCorner_=0;
    static cv::Mat signature(const cv::Mat& image,cv::Rect r){
        r&=cv::Rect(0,0,image.cols,image.rows);
        cv::Mat out;
        if(r.width>=8&&r.height>=8)
            cv::resize(image(r),out,cv::Size(24,36),0,0,cv::INTER_AREA);
        return out;
    }
    static double similarity(const cv::Mat& a,const cv::Mat& b){
        if(a.empty()||b.empty())return -1.;
        cv::Mat result,delta;
        cv::matchTemplate(a,b,result,cv::TM_CCOEFF_NORMED);
        cv::absdiff(a,b,delta);
        const auto d=cv::mean(delta);
        if((d[0]+d[1]+d[2])/3>65)return -1.;
        return result.at<float>(0,0);
    }
    double match(const cv::Mat& image,cv::Rect r)const{
        auto a=signature(image,r);
        return std::max(similarity(a,reference_),similarity(a,latest_));
    }
    // Require a coherent boundary, not a few high-contrast pixels in
    // somebody's face or an arbitrary patch inside a video insert.
    static double edge(const cv::Mat& image,bool vertical,int position,int low,int high){
        const int limit=vertical?image.cols:image.rows;
        if(position<=0||position>=limit)return 100;
        int strong=0,n=0;
        for(int p=low+2;p<high-2;p+=std::max(1,(high-low)/24)){
            auto a=vertical?image.at<cv::Vec3b>(p,position-1):image.at<cv::Vec3b>(position-1,p);
            auto b=vertical?image.at<cv::Vec3b>(p,position):image.at<cv::Vec3b>(position,p);
            int d=0;for(int c=0;c<3;++c)d=std::max(d,std::abs(int(a[c])-b[c]));
            strong+=d>=18;++n;
        }
        return n?100.*strong/n:0;
    }
    static cv::Rect refine(const cv::Mat& image,cv::Rect r){
        auto best=[&](bool v,int pos,int low,int high){
            const int limit=v?image.cols:image.rows;
            if(pos<8)return 0;
            if(pos>limit-8)return limit;
            int result=pos;double score=edge(image,v,pos,low,high);
            for(int i=std::max(1,pos-12);i<=std::min(limit-1,pos+12);++i){
                const double value=edge(image,v,i,low,high);
                if(value>score){score=value;result=i;}
            }
            return result;
        };
        int l=best(true,r.x,r.y,r.y+r.height),rr=best(true,r.x+r.width,r.y,r.y+r.height);
        int t=best(false,r.y,l,rr),b=best(false,r.y+r.height,l,rr);
        if(rr-l<8||b-t<8)return {};
        return {l,t,rr-l,b-t};
    }
    static bool bounded(const cv::Mat& image,cv::Rect r){
        if(r.width<8||r.height<8||r.x<0||r.y<0||r.x+r.width>image.cols||r.y+r.height>image.rows)return false;
        int inside=0,strong=0;
        auto test=[&](bool v,int pos,int low,int high,int limit){
            if(pos>0&&pos<limit){++inside;strong+=edge(image,v,pos,low,high)>=38;}
        };
        test(true,r.x,r.y,r.y+r.height,image.cols);
        test(true,r.x+r.width,r.y,r.y+r.height,image.cols);
        test(false,r.y,r.x,r.x+r.width,image.rows);
        test(false,r.y+r.height,r.x,r.x+r.width,image.rows);
        return inside>=2 && strong>=std::max(2,inside-1);
    }
public:
    bool known()const{return !reference_.empty();}
    void remember(const cv::Mat& image,cv::Rect r){
        auto sig=signature(image,r);
        if(sig.empty())return;
        if(reference_.empty())reference_=sig;
        latest_=sig;
    }
    bool resembles(const cv::Mat& image,cv::Rect r,double threshold=.55)const{
        return known()&&match(image,r)>=threshold;
    }
    void clearPosition(){last_={};nextSearch_=0;nextCorner_=0;}
    void initialPosition(cv::Rect r){last_=r;}
    cv::Rect locate(const cv::Mat& image,MotionPlan::Time t){
        if(!known())return {};
        const bool currentValid=last_.area()&&match(image,last_)>=.55&&bounded(image,last_);
        // The global template search can match only the inner part of a
        // real camera. In a corner, prefer its independently verified
        // outer boundary, including after a provisional template match.
        // Revisiting it periodically prevents a narrow mask from sticking
        // forever and treating the moving edge of the camera as content.
        if(t>=nextCorner_||!currentValid){
            nextCorner_=t+200000;
            const auto p=corner_.observe(image.data,image.step[0],image.cols,image.rows,t);
            if(p.width){
                cv::Rect r(p.x,p.y,p.width,p.height);
                const double overlap=double((r&last_).area())/std::max(1,(r|last_).area());
                const bool compatible=!currentValid||
                    (overlap>=.55&&r.area()*100>=last_.area()*95);
                if(compatible&&match(image,r)>=.55&&bounded(image,r)){
                    last_=r;
                    if(t>=nextUpdate_){latest_=signature(image,last_);nextUpdate_=t+1000000;}
                    return last_;
                }
            }
        }
        if(currentValid){
            if(t>=nextUpdate_){latest_=signature(image,last_);nextUpdate_=t+1000000;}
            return last_;
        }
        last_={};
        if(t<nextSearch_)return {};
        nextSearch_=t+450000;
        cv::Mat overview;const double factor=192./image.cols;
        cv::resize(image,overview,cv::Size(192,std::max(1,int(std::round(image.rows*factor)))),0,0,cv::INTER_AREA);
        double best=.70;cv::Rect found;
        for(int w=10;w<=46;w+=2)for(double ratio:{.7,1.,1.4}){
            const int h=std::max(8,int(std::round(w*double(reference_.rows)/reference_.cols*ratio)));
            if(h>=overview.rows||size_t(w)*h>overview.total()/8)continue;
            cv::Mat templ,correlation;
            cv::resize(latest_.empty()?reference_:latest_,templ,cv::Size(w,h),0,0,cv::INTER_AREA);
            cv::matchTemplate(overview,templ,correlation,cv::TM_CCOEFF_NORMED);
            double high=0;cv::Point loc;
            cv::minMaxLoc(correlation,nullptr,&high,nullptr,&loc);
            const int xmax=correlation.cols-1,ymax=correlation.rows-1;
            for(const auto pt:{loc,cv::Point(0,0),cv::Point(xmax,0),cv::Point(0,ymax),cv::Point(xmax,ymax)}){
                if(correlation.at<float>(pt)<best-.12)continue;
                const int rw=int(std::round(w/factor)),rh=int(std::round(h/factor));
                cv::Rect r(pt.x==xmax?image.cols-rw:int(pt.x/factor),
                           pt.y==ymax?image.rows-rh:int(pt.y/factor),rw,rh);
                r&=cv::Rect(0,0,image.cols,image.rows);
                r=refine(image,r);
                if(!bounded(image,r))continue;
                const double score=match(image,r);
                if(score>best){best=score;found=r;}
            }
        }
        if(found.area()){last_=found;nextUpdate_=t+1000000;}
        return last_;
    }
};
}
