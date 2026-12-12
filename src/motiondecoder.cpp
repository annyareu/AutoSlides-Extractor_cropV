// Separate full-decode analysis. Does not change ASE's keyframe extractor.
#include "hardwaredecoder.h"
#include "colorconversion.h"
#include <algorithm>
#include <cmath>

bool HardwareDecoder::motionVideoSpan(qint64& durationUs) const
{
    if (!m_formatContext || m_videoStreamIndex < 0) return false;
    const AVStream* st=m_formatContext->streams[m_videoStreamIndex];
    if (st->duration==AV_NOPTS_VALUE || st->duration<=0 || st->start_time==AV_NOPTS_VALUE ||
        st->time_base.num<=0 || st->time_base.den<=0) return false;
    const auto origin=av_rescale_q(st->start_time,st->time_base,AVRational{1,1000000});
    if(m_formatContext->start_time!=AV_NOPTS_VALUE && std::abs(origin-m_formatContext->start_time)>1000)
        return false;
    durationUs=av_rescale_q(st->duration,st->time_base,AVRational{1,1000000});
    return durationUs>0;
}

bool HardwareDecoder::scanMotionFrames(const std::function<bool(const cv::Mat&,qint64)>& callback,
                                       int maxWidth)
{
    qint64 duration=0;
    if(!callback || !m_codecContext || m_useHardwareAcceleration || maxWidth<32 ||
       m_videoInfo.width<=0 || m_videoInfo.height<=0 || !motionVideoSpan(duration)) {
        m_lastError="Unknown video clock/duration or unsupported motion decoder";return false;
    }
    const auto* st=m_formatContext->streams[m_videoStreamIndex];
    if(av_seek_frame(m_formatContext,m_videoStreamIndex,st->start_time,AVSEEK_FLAG_BACKWARD)<0) {
        m_lastError="Cannot seek to start of video";return false;
    }
    avcodec_flush_buffers(m_codecContext);
    const int w=std::min(maxWidth,m_videoInfo.width);
    const int h=std::max(1,int(std::llround(double(m_videoInfo.height)*w/m_videoInfo.width)));
    qint64 last=-1;bool valid=true;
    cv::Mat image(h,w,CV_8UC3);
    auto onFrame=[&](AVFrame* frame){
        if(!valid || m_shouldCancel) return;
        int64_t ts=frame->best_effort_timestamp;
        if(ts==AV_NOPTS_VALUE) ts=frame->pts;
        if(ts==AV_NOPTS_VALUE || (frame->flags&AV_FRAME_FLAG_CORRUPT) || frame->decode_error_flags ||
           frame->width!=m_videoInfo.width || frame->height!=m_videoInfo.height) {valid=false;return;}
        if(ts<st->start_time) return;
        const qint64 t=av_rescale_q(ts-st->start_time,st->time_base,AVRational{1,1000000});
        if(t<=last || t>=duration){valid=false;return;}
        // Convert directly to the analysis resolution; never allocate a full-size
        // BGR image for each decoded frame.
        m_swsContext=sws_getCachedContext(m_swsContext,frame->width,frame->height,
            AVPixelFormat(frame->format),w,h,AV_PIX_FMT_BGR24,SWS_AREA,nullptr,nullptr,nullptr);
        const auto color=ASEColor::frame(frame,st->codecpar);
        if(!ASEColor::toBgr(m_swsContext,color)){valid=false;return;}
        if(color.guessed) m_colorAssumed=true;
        uint8_t* dst[4]={image.data,nullptr,nullptr,nullptr};
        int stride[4]={int(image.step[0]),0,0,0};
        if(sws_scale(m_swsContext,frame->data,frame->linesize,0,frame->height,dst,stride)!=h){
            valid=false;return;
        }
        last=t;
        if(!callback(image,t))valid=false;
    };
    int ret=0;
    while(valid && !m_shouldCancel && (ret=av_read_frame(m_formatContext,m_packet))>=0) {
        if(m_packet->stream_index==m_videoStreamIndex)
            valid=sendPacketAndDrain(m_packet,onFrame) && valid;
        av_packet_unref(m_packet);
    }
    if(!valid || m_shouldCancel || ret!=AVERROR_EOF || !sendPacketAndDrain(nullptr,onFrame) ||
       !valid || last<0 || m_shouldCancel){
        m_lastError="Motion scan cancelled, decode error or invalid presentation timestamps";return false;
    }
    return true;
}
