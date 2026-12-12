#include "colorconversion.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
int main(){
    struct M { AVColorSpace space; double kr,kb; };
    for(auto m: {M{AVCOL_SPC_SMPTE170M,.299,.114}, M{AVCOL_SPC_BT709,.2126,.0722}, M{AVCOL_SPC_BT2020_NCL,.2627,.0593}})
    for(auto range:{AVCOL_RANGE_MPEG,AVCOL_RANGE_JPEG}){
        auto spec=ASEColor::resolve(m.space,range,AVCOL_PRI_UNSPECIFIED,AVCOL_TRC_UNSPECIFIED,AV_PIX_FMT_YUV444P,16);
        auto* ctx=sws_getContext(16,16,AV_PIX_FMT_YUV444P,16,16,AV_PIX_FMT_BGR24,SWS_BILINEAR,nullptr,nullptr,nullptr);
        if(!ctx||!ASEColor::toBgr(ctx,spec))throw std::runtime_error("color matrix setup");
        for(auto yuv:{std::array<int,3>{100,90,160},std::array<int,3>{170,140,110},std::array<int,3>{128,128,128},std::array<int,3>{65,150,95}}){
            std::array<uint8_t,512> y,u,v;y.fill(yuv[0]);u.fill(yuv[1]);v.fill(yuv[2]);
            std::array<uint8_t,1536> out{};
            const uint8_t* src[4]={y.data(),u.data(),v.data(),nullptr};int ss[4]={16,16,16,0};
            uint8_t* dst[4]={out.data(),nullptr,nullptr,nullptr};int ds[4]={48,0,0,0};
            if(sws_scale(ctx,src,ss,0,16,dst,ds)!=16)throw std::runtime_error("color conversion failed");
            const bool full=range==AVCOL_RANGE_JPEG;const double kg=1-m.kr-m.kb;
            const double yy=full?yuv[0]:(yuv[0]-16)*255./219, cb=(yuv[1]-128)*(full?1.:255./224),cr=(yuv[2]-128)*(full?1.:255./224);
            const double expected[3]={yy+2*(1-m.kb)*cb,yy-2*m.kb*(1-m.kb)/kg*cb-2*m.kr*(1-m.kr)/kg*cr,yy+2*(1-m.kr)*cr};
            for(int i=0;i<3;++i)if(std::abs(int(out[i])-int(std::lround(std::clamp(expected[i],0.,255.))))>3)throw std::runtime_error("color reference differs");
        }
        sws_freeContext(ctx);
    }
    std::cout<<"24 numerical color references passed\n";
}
