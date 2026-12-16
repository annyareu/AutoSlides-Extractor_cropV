#pragma once
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

// Compare foreground text shapes independent of language and position.
// Suppression requires a strong match of all qualifying lines. If the
// image is not predominantly text, keep the existing slide decision.
namespace ASEScreen {
class TextPattern {
    struct Line { double aspect; cv::Mat shape; int polarity; };
    std::vector<Line> lines_;
    bool valid_=false;
    int letters_=0,coverage_=0;

    static TextPattern fromMask(const cv::Mat& strokes,int polarity){
        TextPattern p;
        cv::Mat glyphs=cv::Mat::zeros(strokes.size(),CV_8U),labels,stats,centers;
        const int n=cv::connectedComponentsWithStats(strokes,labels,stats,centers,8,CV_32S);
        std::vector<bool> accepted(n,false);
        for(int i=1;i<n;++i){
            const auto* v=stats.ptr<int>(i);
            int w=v[cv::CC_STAT_WIDTH],h=v[cv::CC_STAT_HEIGHT],a=v[cv::CC_STAT_AREA];
            if(h>=4 && h<=std::max(16,strokes.rows/9) && w>=2 &&
               w<=3*h && a>=5 && a<=strokes.rows*strokes.cols/1000){
                accepted[i]=true;++p.letters_;
            }
        }
        if(p.letters_<12)return p;
        for(int y=0;y<labels.rows;++y){
            const auto* in=labels.ptr<int>(y);auto* out=glyphs.ptr<unsigned char>(y);
            for(int x=0;x<labels.cols;++x)if(accepted[in[x]])out[x]=255;
        }
        const int total=cv::countNonZero(strokes),glyphCount=cv::countNonZero(glyphs);
        p.coverage_=total?glyphCount*100/total:0;
        if(!total || glyphCount<strokes.total()/1200 || p.coverage_<60)return p;
        cv::Mat groups;
        cv::dilate(glyphs,groups,cv::getStructuringElement(cv::MORPH_RECT,cv::Size(17,3)));
        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(groups,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
        int grouped=0,elongated=0;
        for(const auto& contour:contours){
            cv::Rect r=cv::boundingRect(contour);
            if(r.width<2||r.height<5||r.height>strokes.rows/7)continue;
            const auto region=glyphs(r);
            std::vector<cv::Point> points;cv::findNonZero(region,points);
            if(points.size()<5)continue;
            const auto box=cv::boundingRect(points);
            if(box.width<2||box.height<4)continue;
            if(box.width>=24&&box.width>=2*box.height)++elongated;
            const double aspect=double(box.width)/box.height;
            cv::Mat line;
            // Keep the natural aspect ratio and sufficient resolution for
            // a single digit or short word. Do not discard numeric labels.
            cv::resize(region(box),line,cv::Size(std::clamp(int(std::round(aspect*32)),4,1024),32),0,0,cv::INTER_AREA);
            cv::threshold(line,line,96,255,cv::THRESH_BINARY);
            grouped+=int(points.size());
            p.lines_.push_back({aspect,line,polarity});
        }
        p.valid_=elongated>=2 && p.lines_.size()<=200 && grouped*100>=glyphCount*95;
        return p;
    }
public:
    bool valid()const{return valid_;}
    int letters()const{return letters_;}
    int coverage()const{return coverage_;}
    int lines()const{return int(lines_.size());}
    static TextPattern from(const cv::Mat& image){
        if(image.cols<160||image.rows<90)return {};
        cv::Mat gray,bright,dark;
        cv::cvtColor(image,gray,cv::COLOR_BGR2GRAY);
        const auto kernel=cv::getStructuringElement(cv::MORPH_RECT,cv::Size(7,7));
        cv::morphologyEx(gray,bright,cv::MORPH_TOPHAT,kernel);
        cv::morphologyEx(gray,dark,cv::MORPH_BLACKHAT,kernel);
        cv::threshold(bright,bright,46,255,cv::THRESH_BINARY);
        cv::threshold(dark,dark,46,255,cv::THRESH_BINARY);
        // Keep polarities separate. Combining shadows and bright strokes
        // before segmentation joins neighbouring letters into large blobs.
        auto a=fromMask(bright,1),b=fromMask(dark,-1);
        if(a.valid_&&b.valid_){
            a.lines_.insert(a.lines_.end(),b.lines_.begin(),b.lines_.end());
            a.letters_+=b.letters_;
            return a;
        }
        if(a.valid_)return a;
        if(b.valid_)return b;
        return a.letters_>=b.letters_?a:b;
    }
    bool same(const TextPattern& other)const{
        if(!valid_||!other.valid_||lines_.size()!=other.lines_.size())return false;
        std::vector<bool> used(other.lines_.size(),false);
        for(const auto& a:lines_){
            double best=0;size_t index=0;
            for(size_t j=0;j<other.lines_.size();++j){
                if(used[j])continue;
                const auto& b=other.lines_[j];
                if(a.polarity!=b.polarity||std::abs(a.aspect/b.aspect-1.)>.04)continue;
                cv::Mat inter,uni,aligned=b.shape;
                if(aligned.size()!=a.shape.size())cv::resize(b.shape,aligned,a.shape.size(),0,0,cv::INTER_NEAREST);
                cv::bitwise_and(a.shape,aligned,inter);cv::bitwise_or(a.shape,aligned,uni);
                const int all=cv::countNonZero(uni);
                double similarity=all?double(cv::countNonZero(inter))/all:0;
                for(int x=0;x<uni.cols;x+=8){
                    const cv::Rect part(x,0,std::min(8,uni.cols-x),uni.rows);
                    const int u=cv::countNonZero(uni(part));
                    if(u>=8&&cv::countNonZero(inter(part))*100<u*95){
                        similarity=0;break;
                    }
                }
                if(similarity>best){best=similarity;index=j;}
            }
            if(best<.985)return false;
            used[index]=true;
        }
        return true;
    }
};
}
