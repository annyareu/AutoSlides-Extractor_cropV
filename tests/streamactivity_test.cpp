#include "streamactivity.h"
#include <iostream>
int main(){
    using namespace ASEScreen;
    constexpr int w=160,h=90; 
    StreamActivity detector(4000000);
    std::vector<unsigned char> p(w*h*3,40);
    for(int k=0;k<120;++k){
        // Isolated slide changes and a tiny cursor; then continuous video.
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)for(int c=0;c<3;++c)
            p[3*(y*w+x)+c]=(k>=30 && k<90)?((x+y+k*37)%220+16):(k>=90?90:40);
        if(k<30)p[3*(40*w+k)]=255;
        detector.observe(p.data(),w*3,w,h,(1000000LL*k)/30);
    }
    auto r=detector.finish();
    if(r.size()!=1 || r[0].start<900000 || r[0].start>1050000 || r[0].end<2900000 || r[0].end>3200000)return 1;
    std::cout<<"Static, cursor and continuous video differentiation PASS\n";
}
