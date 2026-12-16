#pragma once
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

// A conservative comparison of text-shaped foreground strokes. This is
// independent of language and requires neither OCR nor a learned model.
// Only predominantly text slides qualify; uncertain content is kept.
namespace ASEScreen {
class TextPattern {
    struct Line { double aspect; cv::Mat shape; };
    std::vector<Line> lines_;
    bool valid_=false;
public:
    bool valid()const{return valid_;}
    static TextPattern from(const cv::Mat& image){
        TextPattern p;
        if(image.cols<160||image.rows<90)return p;
        cv::Mat gray,bright,dark,strokes,glyphs=cv::Mat::zeros(image.size(),CV_8U);
        cv::cvtColor(image,gray,cv::COLOR_BGR2GRAY);
        const auto kernel=cv::getStructuringElement(cv::MORPH_RECT,cv::Size(7,7));
        cv::morphologyEx(gray,bright,cv::MORPH_TOPHAT,kernel);
        cv::morphologyEx(gray,dark,cv::MORPH_BLACKHAT,kernel);
        cv::max(bright,dark,strokes);cv::threshold(strokes,strokes,46,255,cv::THRESH_BINARY);
        cv::Mat labels,stats,centers;
        const int n=cv::connectedComponentsWithStats(strokes,labels,stats,centers,8,CV_32S);
        std::vector<bool> accepted(n,false);
        int letters=0;
        for(int i=1;i<n;++i){
            const auto* v=stats.ptr<int>(i);
            int w=v[cv::CC_STAT_WIDTH],h=v[cv::CC_STAT_HEIGHT],a=v[cv::CC_STAT_AREA];
            if(h>=4 && h<=std::max(16,image.rows/9) && w>=2 &&
               w<=3*h && a>=5 && a<=image.rows*image.cols/1000){
                accepted[i]=true;++letters;
            }
        }
        if(letters<12)return p;
        for(int y=0;y<labels.rows;++y){
            const auto* in=labels.ptr<int>(y);auto* out=glyphs.ptr<unsigned char>(y);
            for(int x=0;x<labels.cols;++x)if(accepted[in[x]])out[x]=255;
        }
        const int total=cv::countNonZero(strokes),glyphCount=cv::countNonZero(glyphs);
        if(!total || glyphCount<image.total()/1000 || glyphCount*100<total*65)return p;
        cv::Mat groups;
        cv::dilate(glyphs,groups,cv::getStructuringElement(cv::MORPH_RECT,cv::Size(17,3)));
        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(groups,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
        int grouped=0;
        for(const auto& contour:contours){
            cv::Rect r=cv::boundingRect(contour);
            if(r.width<28||r.height<5||r.height>image.rows/7)continue;
            const auto region=glyphs(r);
            std::vector<cv::Point> points;cv::findNonZero(region,points);
            if(points.size()<32)continue;
            const auto box=cv::boundingRect(points);
            if(box.width<24 || box.width<2*box.height)continue;
            cv::Mat line;
            cv::resize(region(box),line,cv::Size(128,24),0,0,cv::INTER_AREA);
            cv::threshold(line,line,96,255,cv::THRESH_BINARY);
            grouped+=int(points.size());
            p.lines_.push_back({double(box.width)/box.height,line});
        }
        p.valid_=p.lines_.size()>=2 && p.lines_.size()<=100 && grouped*100>=glyphCount*60;
        return p;
    }
    bool same(const TextPattern& other)const{
        if(!valid_||!other.valid_||lines_.size()!=other.lines_.size())return false;
        std::vector<bool> used(other.lines_.size(),false);
        for(const auto& a:lines_){
            double best=0;size_t index=0;
            for(size_t j=0;j<other.lines_.size();++j){
                if(used[j])continue;
                const auto& b=other.lines_[j];
                if(std::abs(a.aspect/b.aspect-1.)>.12)continue;
                // A tiny changed word may matter even if a long line still
                // has almost the same total area. Inspect local parts too.
                cv::Mat inter,uni;
                cv::bitwise_and(a.shape,b.shape,inter);cv::bitwise_or(a.shape,b.shape,uni);
                const int all=cv::countNonZero(uni);
                double similarity=all?double(cv::countNonZero(inter))/all:0;
                for(int x=0;x<128;x+=8){
                    const cv::Rect part(x,0,8,24);
                    const int u=cv::countNonZero(uni(part));
                    if(u>=12&&cv::countNonZero(inter(part))*100<u*80){
                        similarity=0;break;
                    }
                }
                if(similarity>best){best=similarity;index=j;}
            }
            if(best<.94)return false;
            used[index]=true;
        }
        return true;
    }
};
}
