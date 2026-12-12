#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
namespace ASEContent {
// Conservative tile comparison in full source geometry: do not average a
// small UI/text change over the whole picture. Differences can only cause
// retention, never shorten a user-marked interval.
inline bool differs(const unsigned char* a,std::size_t as,const unsigned char* b,std::size_t bs,int w,int h) {
    if(!a||!b||w<=0||h<=0)return true;
    for(int y=0;y<h;y+=4)for(int x=0;x<w;x+=4){
        int sum=0,strong=0,n=0;
        for(int yy=y;yy<std::min(h,y+4);++yy){
            auto ar=a+std::size_t(yy)*as;auto br=b+std::size_t(yy)*bs;
            for(int xx=x;xx<std::min(w,x+4);++xx){
                int d=0;for(int k=0;k<3;++k)d=std::max(d,std::abs(int(ar[3*xx+k])-int(br[3*xx+k])));
                if(d>=80)return true;
                strong+=d>=32;sum+=d;++n;
            }
        }
        if(strong>=2||sum>=10*n)return true;
    }
    return false;
}
}
