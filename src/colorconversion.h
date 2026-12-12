#pragma once
extern "C" {
#include <libavcodec/codec_par.h>
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#include <cstring>

// RGB samples retain the source SDR transfer/gamut. The matrix and range
// specify the Y'CbCr <-> R'G'B' conversion, not a gamut conversion or tone map.
namespace ASEColor {
struct Spec {
    AVColorSpace space=AVCOL_SPC_UNSPECIFIED;
    AVColorRange range=AVCOL_RANGE_UNSPECIFIED;
    AVColorPrimaries primaries=AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic transfer=AVCOL_TRC_UNSPECIFIED;
    int coefficients=SWS_CS_ITU709;
    bool guessed=false, supported=true, rgb=false;
};
inline Spec resolve(AVColorSpace space, AVColorRange range, AVColorPrimaries primaries,
                    AVColorTransferCharacteristic transfer, AVPixelFormat pixel, int height)
{
    Spec s;
    const auto* desc=av_pix_fmt_desc_get(pixel);
    s.rgb=desc && (desc->flags & AV_PIX_FMT_FLAG_RGB);
    if(space==AVCOL_SPC_UNSPECIFIED || space==AVCOL_SPC_RGB) {
        s.guessed=space==AVCOL_SPC_UNSPECIFIED;
        space=height>=720?AVCOL_SPC_BT709:AVCOL_SPC_SMPTE170M;
    }
    switch(space) {
        case AVCOL_SPC_BT709: s.coefficients=SWS_CS_ITU709; break;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M: s.coefficients=SWS_CS_ITU601; break;
        case AVCOL_SPC_FCC: s.coefficients=SWS_CS_FCC; break;
        case AVCOL_SPC_SMPTE240M: s.coefficients=SWS_CS_SMPTE240M; break;
        case AVCOL_SPC_BT2020_NCL: s.coefficients=SWS_CS_BT2020; break;
        default: s.supported=false; break; // e.g. nonlinear BT.2020 CL / ICtCp
    }
    if(transfer==AVCOL_TRC_SMPTE2084 || transfer==AVCOL_TRC_ARIB_STD_B67)
        s.supported=false; // no implicit HDR-to-SDR tone mapping
    if(range==AVCOL_RANGE_UNSPECIFIED) {
        s.guessed=true;
        const char* name=av_get_pix_fmt_name(pixel);
        range=(s.rgb || (name && std::strncmp(name,"yuvj",4)==0))?AVCOL_RANGE_JPEG:AVCOL_RANGE_MPEG;
    }
    s.space=space;s.range=range;s.primaries=primaries;s.transfer=transfer;
    return s;
}
inline Spec parameters(const AVCodecParameters* p) {
    return resolve(p->color_space,p->color_range,p->color_primaries,p->color_trc,
                   AVPixelFormat(p->format),p->height);
}
inline Spec frame(const AVFrame* f,const AVCodecParameters* p) {
    return resolve(f->colorspace!=AVCOL_SPC_UNSPECIFIED?f->colorspace:p->color_space,
        f->color_range!=AVCOL_RANGE_UNSPECIFIED?f->color_range:p->color_range,
        f->color_primaries!=AVCOL_PRI_UNSPECIFIED?f->color_primaries:p->color_primaries,
        f->color_trc!=AVCOL_TRC_UNSPECIFIED?f->color_trc:p->color_trc,
        AVPixelFormat(f->format),f->height);
}
inline bool toBgr(SwsContext* ctx,const Spec& s) {
    if(!ctx || !s.supported) return false;
    if(s.rgb) return true;
    const int* c=sws_getCoefficients(s.coefficients);
    return c && sws_setColorspaceDetails(ctx,c,s.range==AVCOL_RANGE_JPEG,c,1,0,1<<16,1<<16)>=0;
}
inline bool toYuv(SwsContext* ctx,const Spec& s) {
    if(!ctx || !s.supported) return false;
    const int* c=sws_getCoefficients(s.coefficients);
    return c && sws_setColorspaceDetails(ctx,c,1,c,s.range==AVCOL_RANGE_JPEG,0,1<<16,1<<16)>=0;
}
inline void tag(AVFrame* f,const Spec& s) {
    f->colorspace=s.space;f->color_range=s.range;
    f->color_primaries=s.primaries;f->color_trc=s.transfer;
}
}
