#include "autocontent.h"
#include "screenactivity.h"
#include "cornerpanel.h"
#include "paneltracker.h"
#include <iostream>
#include <stdexcept>
#include <vector>
int main(){
    const int w=64,h=48;std::vector<unsigned char> a(w*h*3,100),b=a;
    auto diff=[&]{return ASEContent::differs(a.data(),w*3,b.data(),w*3,w,h);};
    auto check=[](bool v){if(!v)throw std::runtime_error("content regression");};
    check(!diff());for(auto& x:b)x+=3;check(!diff());b=a;b[3*(w*21+31)]=200;check(diff());
    b=a;for(int i=0;i<3;++i)b[3*(w*21+31+i)]=145;check(diff());
    b=a;for(int y=20;y<28;++y)for(int x=32;x<40;++x)b[3*(w*y+x)]=115;check(diff());
    b=a;check(!diff());check(ASEContent::differs(nullptr,0,b.data(),w*3,w,h));
    // Check the separate screen policy with non-contiguous rows.
    const int stride = w*3+9;
    std::vector<unsigned char> background(stride*h, 13);
    auto paint = [&](auto& image,int x,int y,int width,int height,int value) {
        for(int j=y;j<y+height;++j) for(int i=x;i<x+width;++i)
            for(int c=0;c<3;++c) image[j*stride+3*i+c]=static_cast<unsigned char>(value);
    };
    auto cursor = [&](int x){
        auto image=background;
        for(int i=0;i<7;++i) paint(image,x,8+i,1+i/2,1,240);
        return image;
    };
    ASEScreen::Detector scan(10000000);
    auto observe = [&](const auto& frame, MotionPlan::Time t) {
        return scan.observe(frame.data(),stride,w,h,t);
    };
    check(observe(cursor(4),0));
    check(!observe(cursor(20),500000));
    check(!observe(cursor(41),1000000));
    auto text=cursor(41);
    paint(text,21,26,2,7,210);
    check(observe(text,3000000)); // one typed character
    check(!observe(text,3500000));
    auto menu=text;
    paint(menu,8,16,24,16,25);
    check(observe(menu,6000000)); // even a low-contrast transient
    check(observe(text,6033333));
    check(!observe(text,6100000));
    check(!observe(text,9000000));
    check(scan.finish()==(std::vector<MotionPlan::Range>{{5850000,6183333}}));
    // Slow slides must not acquire 30 fps just because the next change
    // occurs before two seconds. A rapid open/close is still live.
    ASEScreen::Detector slides(6000000);
    for(int n=0;n<60;++n) {
        const auto& im=(n/15)%2 ? menu : background;
        check(slides.observe(im.data(),stride,w,h,n*100000)==(n%15==0));
    }
    check(slides.finish().empty());
    ASEScreen::Detector fade(5000000);
    check(fade.observe(background.data(),stride,w,h,0));
    auto dim=background;
    paint(dim,9,10,40,16,17);
    check(!fade.observe(dim.data(),stride,w,h,43000));
    paint(dim,9,10,40,16,22);
    check(fade.observe(dim.data(),stride,w,h,85000)); // accumulates vs held frame
    bool bad=false;
    try{fade.observe(dim.data(),stride,w-1,h,92000);}
    catch(const std::invalid_argument&){bad=true;}
    check(bad);
    // Suggest a textured, corner-aligned inset, never a flat UI panel.
    const int pitch=325;
    std::vector<unsigned char> gray(pitch*180,16);
    auto panel = [&]{return ASEScreen::cornerPanel(gray.data(),pitch,320,180);};
    check(panel().width==0);
    for(int y=132;y<180;++y) for(int x=286;x<320;++x)
        gray[y*pitch+x]=160;
    check(panel().width==0);
    for(int y=132;y<180;++y) for(int x=286;x<320;++x)
        gray[y*pitch+x]+=static_cast<unsigned char>((3*x+5*y)%30);
    const auto inset=panel();
    check(inset.x==286 && inset.y==132 && inset.width==34 && inset.height==48);
    check(ASEScreen::cornerPanel(nullptr,0,320,180).width==0);
    ASEScreen::PanelTracker tracker;
    std::vector<unsigned char> panelImage(320*180*3);
    for(int y=0;y<180;++y)for(int x=0;x<320;++x)
        std::fill_n(panelImage.data()+3*(320*y+x),3,gray[pitch*y+x]);
    check(!tracker.observe(panelImage.data(),960,320,180,0).width);
    check(tracker.observe(panelImage.data(),960,320,180,500000).width==34);
    std::fill(panelImage.begin(),panelImage.end(),0);
    check(!tracker.observe(panelImage.data(),960,320,180,533333).width);
    ASEScreen::Detector blink(4000000);
    for(int n=0;n<40;++n){
        auto im=background;
        if(n%2)paint(im,20,20,2,7,210);
        check(blink.observe(im.data(),stride,w,h,n*100000));
    }
    check(blink.finish().empty());
    std::cout<<"auto content and screen activity tests passed\n";
}
