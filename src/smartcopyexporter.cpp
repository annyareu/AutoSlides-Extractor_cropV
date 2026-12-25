// Restricted, fail-closed smart rendering: H.264 AVC1 -> AVC3 MP4, AAC copy.
// B-frame GOPs are retained whole, with original PTS/DTS and VCL NAL bytes.
// Sparse stills occupy existing decode-time slots. No full-video re-encode.
#include "smartcopyexporter.h"
#include "screencapture.h"
#include "muxclock.h"
#include "isobmffclock.h"
#include "hardwaredecoder.h"
#include "autocontent.h"
#include <QSaveFile>
#include "colorconversion.h"
#include "decodecoverage.h"
#include "smartcopyplan.h"
#include "motionmap.h"
#include "timelinemetadata.h"
#include "imageiohelper.h"
#include <QByteArray>
#include <QCryptographicHash>
#include "videoexporttarget.h"
#include <QFileInfo>
#include <QSet>
#include <cmath>
#include <cstring>
#include <memory>
#include <limits>
#include <QByteArrayView>
#include <QStringList>
#include <vector>
#include <libavutil/macros.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

namespace {
using SmartPlan::Time;
struct InputDeleter { void operator()(AVFormatContext* p)const{avformat_close_input(&p);} };
struct CodecDeleter { void operator()(AVCodecContext* p)const{avcodec_free_context(&p);} };
struct PacketDeleter { void operator()(AVPacket* p)const{av_packet_free(&p);} };
struct FrameDeleter { void operator()(AVFrame* p)const{av_frame_free(&p);} };
using Input=std::unique_ptr<AVFormatContext,InputDeleter>;
using Codec=std::unique_ptr<AVCodecContext,CodecDeleter>;
using Packet=std::unique_ptr<AVPacket,PacketDeleter>;
using Frame=std::unique_ptr<AVFrame,FrameDeleter>;
using Sws=std::unique_ptr<SwsContext,decltype(&sws_freeContext)>;
struct Output {
    AVFormatContext* p=nullptr;
    ~Output(){if(p){if(p->pb)avio_closep(&p->pb);avformat_free_context(p);}}
};
void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
void avCheck(int code,const char* text){
    if(code>=0)return;
    char buf[AV_ERROR_MAX_STRING_SIZE]={};
    av_strerror(code,buf,sizeof(buf));
    throw std::runtime_error(std::string(text)+": "+buf);
}
Input openInput(const QString& path){
    AVFormatContext* raw=nullptr;
    const int ret=avformat_open_input(&raw,path.toUtf8().constData(),nullptr,nullptr);
    Input p(raw);avCheck(ret,"Open media");
    avCheck(avformat_find_stream_info(p.get(),nullptr),"Read media streams");return p;
}
struct Nal {const uint8_t* bytes;int length;int type()const{return bytes[0]&31;}};
std::vector<Nal> avccNals(const uint8_t* data,int size){
    require(data && size>0,"Empty AVC access unit");
    std::vector<Nal> out;
    int pos=0;
    while(pos<size){
        require(size-pos>=4,"Truncated AVC NAL length");
        const uint32_t n=(uint32_t(data[pos])<<24)|(uint32_t(data[pos+1])<<16)|
                         (uint32_t(data[pos+2])<<8)|data[pos+3];
        pos+=4;require(n>0&&n<=uint32_t(size-pos),"Invalid AVC NAL length");
        out.push_back({data+pos,int(n)});pos+=int(n);
    }
    require(!out.empty(),"Empty AVC access unit");return out;
}
void appendNal(QByteArray& out,const uint8_t* data,int n){
    const char prefix[4]={char(uint32_t(n)>>24),char(uint32_t(n)>>16),char(uint32_t(n)>>8),char(n)};
    out.append(prefix,4);out.append(reinterpret_cast<const char*>(data),n);
}
bool hasType(const std::vector<Nal>& n,int t){
    // GCC 14.2 at -O3 can return false for all three types in a valid
    // SPS/PPS/SEI/IDR packet with std::any_of here. Keep the validation.
    for (const auto& unit : n) {
        if (unit.type() == t) return true;
    }
    return false;
}
std::vector<QByteArray> parameters(const AVCodecParameters* p){
    const uint8_t* d=p->extradata;const int n=p->extradata_size;
    require(d&&n>=7&&d[0]==1&&(d[4]&3)==3,"Only four-byte AVC length prefixes supported");
    int i=6;std::vector<QByteArray> sets;
    auto read=[&](int count,int type){
        require(count>0,"Missing AVC parameter sets");
        while(count--){
            require(n-i>=2,"Truncated AVC configuration");
            int len=int(d[i])*256+d[i+1];i+=2;
            require(len>0&&len<=n-i&&(d[i]&31)==type,"Invalid AVC parameter set");
            sets.emplace_back(reinterpret_cast<const char*>(d+i),len);i+=len;
        }
    };
    read(d[5]&31,7);require(i<n,"Missing PPS");read(d[i++],8);return sets;
}
// Accept a new complete single SPS/PPS pair only at an independent IDR.
// Screen recordings can change the SPS level/VUI without changing geometry.
// Never prepend the initial avcC after such a switch.
struct RbspReader {
    std::vector<uint8_t> data;
    size_t pos=0;
    explicit RbspReader(const QByteArray& nal) {
        unsigned zeros=0;
        for(qsizetype i=1;i<nal.size();++i){
            const auto v=uint8_t(nal.at(i));
            if(zeros>=2&&v==3){zeros=0;continue;}
            data.push_back(v);zeros=v==0?zeros+1:0;
        }
    }
    unsigned bit(){
        require(pos/8<data.size(),"Truncated AVC parameter set");
        const auto v=(data[pos/8]>>(7-pos%8))&1u;++pos;return v;
    }
    unsigned ue(){
        unsigned zeros=0;while(!bit())require(++zeros<=30,"Invalid AVC parameter ID");
        unsigned value=1;for(unsigned i=0;i<zeros;++i)value=(value<<1)|bit();
        return value-1;
    }
};
struct PairIds { unsigned sps,pps; };
PairIds pairIds(const std::vector<QByteArray>& sets){
    require(sets.size()==2&&!sets[0].isEmpty()&&!sets[1].isEmpty()&&
            (uint8_t(sets[0][0])&31)==7&&(uint8_t(sets[1][0])&31)==8,
            "Changing AVC configuration requires one SPS followed by one PPS");
    RbspReader sps(sets[0]),pps(sets[1]);for(int i=0;i<24;++i)sps.bit();
    const auto sid=sps.ue(),pid=pps.ue(),referenced=pps.ue();
    require(sid<=31&&pid<=255&&referenced==sid,"Invalid AVC SPS/PPS relationship");
    return {sid,pid};
}
struct ParameterState {
    std::vector<QByteArray> active;
    bool switched=false;
    explicit ParameterState(const std::vector<QByteArray>& initial):active(initial){}
    void inspect(const std::vector<Nal>& n,bool output=false){
        bool picture=false,headerAfterPicture=false,different=false;
        std::vector<QByteArray> present;
        for(auto x:n){
            const int type=x.type();
            if(type>=1&&type<=5)picture=true;
            if(type!=7&&type!=8)continue;
            headerAfterPicture=headerAfterPicture||picture;
            QByteArray b(reinterpret_cast<const char*>(x.bytes),x.length);
            different=different||std::find(active.begin(),active.end(),b)==active.end();
            if(std::find(present.begin(),present.end(),b)==present.end())present.push_back(std::move(b));
        }
        require(picture,"Access unit contains no coded picture");
        if(!different)return;
        require(hasType(n,5)&&!headerAfterPicture,
                "AVC configuration changes outside an independent IDR");
        const auto old=pairIds(active),next=pairIds(present);
        // Original source must replace the same IDs. The AVC3 output may
        // alternate between the still encoder's IDs and the source's IDs.
        require(output||(old.sps==next.sps&&old.pps==next.pps),
                "Changing AVC parameter-set identifiers unsupported");
        active=std::move(present);switched=true;
    }
    QByteArray headers()const{
        QByteArray b;for(const auto& n:active)
            appendNal(b,reinterpret_cast<const uint8_t*>(n.constData()),int(n.size()));
        return b;
    }
};
void verifyDecodedClock(const QString& path,const std::vector<Time>& expected,
                        int width,int height,const AVRational tb,
                        const VideoExporter::ProgressFn& progress){
    HardwareDecoder decoder;
    require(decoder.openVideo(path.toUtf8().toStdString(),false,false),"Cannot decode switched AVC configuration");
    std::vector<Time> ordered;ordered.reserve(expected.size());
    for(auto t:expected)ordered.push_back(av_rescale_q(t,tb,AVRational{1,1000000}));
    std::sort(ordered.begin(),ordered.end());
    size_t count=0;
    const bool ok=decoder.scanMotionFrames([&](const cv::Mat& frame,qint64 t){
        if(count>=ordered.size()||std::abs(t-ordered[count])>1||
           frame.empty()||frame.cols!=std::min(width,32)||
           frame.rows!=std::max(1,int(std::llround(double(height)*std::min(width,32)/width))))return false;
        ++count;if(count%128==0&&progress&&!progress(double(count)/ordered.size()))return false;
        return true;
    },32);
    require(ok&&count==ordered.size(),"Switched AVC stream failed complete decode/timestamp verification");
}
struct Digest {
    QCryptographicHash hash{QCryptographicHash::Sha256};
    qint64 count=0;
    void stamp(const AVPacket& p){
        hash.addData(QByteArray::number(qlonglong(p.pts))+":"+QByteArray::number(qlonglong(p.dts))+":");
        ++count;
    }
    void bytes(const uint8_t* p,int n){
        hash.addData(QByteArray::number(n)+":");
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(p),n));
    }
    void audio(const AVPacket& p){
        stamp(p);bytes(p.data,p.size);
        hash.addData(QByteArray::number(qlonglong(p.duration))+":");
        size_t size=0;const uint8_t* skip=av_packet_get_side_data(&p,AV_PKT_DATA_SKIP_SAMPLES,&size);
        if(skip&&size>=10)bytes(skip,10);else hash.addData("no-skip:");
    }
    void video(const AVPacket& p,const std::vector<Nal>& n,const ParameterState* state=nullptr){
        stamp(p);
        if(state){
            hash.addData(QByteArray::number(state->active.size())+":");
            for(const auto& set:state->active)bytes(reinterpret_cast<const uint8_t*>(set.constData()),int(set.size()));
        }
        for(auto x:n)if(x.type()!=7&&x.type()!=8&&x.type()!=9)bytes(x.bytes,x.length);
    }
};
bool equalDigest(Digest& a,Digest& b){return a.count==b.count&&a.hash.result()==b.hash.result();}
const char* profileName(int profile){
    switch(profile&255){case 66:return "baseline";case 77:return "main";case 100:return "high";default:return nullptr;}
}
struct StillEncoder {
    Codec codec;Frame frame;Packet packet;Sws sws{nullptr,sws_freeContext};
    int cached=-1;int width=0,height=0;
    StillEncoder(const AVStream* v,int crf,bool screen){
        const auto* p=v->codecpar;
        const AVCodec* enc=avcodec_find_encoder_by_name("libx264");
        require(enc,"Smart Copy needs libx264");
        codec.reset(avcodec_alloc_context3(enc));frame.reset(av_frame_alloc());packet.reset(av_packet_alloc());
        require(codec&&frame&&packet,"Cannot allocate still encoder");
        width=p->width;height=p->height;
        codec->width=width;codec->height=height;codec->pix_fmt=AV_PIX_FMT_YUV420P;
        codec->time_base=v->time_base;
        codec->framerate=v->avg_frame_rate.num>0&&v->avg_frame_rate.den>0?v->avg_frame_rate:AVRational{25,1};
        codec->sample_aspect_ratio={1,1};codec->thread_count=1;codec->gop_size=screen?90:1;codec->max_b_frames=0;
        const auto color=ASEColor::parameters(p);
        require(color.supported,"Unsupported SDR color matrix or HDR transfer");
        codec->color_range=color.range;codec->colorspace=color.space;
        codec->color_primaries=p->color_primaries;codec->color_trc=p->color_trc;
        codec->chroma_sample_location=p->chroma_location;
        avCheck(av_opt_set(codec->priv_data,"preset",screen?"veryfast":"medium",0),"Set x264 preset");
        avCheck(av_opt_set(codec->priv_data,"tune","zerolatency",0),"Set x264 low-delay mode");
        avCheck(av_opt_set(codec->priv_data,"profile",profileName(p->profile),0),"Set x264 profile");
        avCheck(av_opt_set_double(codec->priv_data,"crf",crf,0),"Set CRF");
        if(screen)avCheck(av_opt_set_int(codec->priv_data,"forced-idr",1,0),"Enable independent screen transitions");
        avCheck(av_opt_set(codec->priv_data,"x264-params",screen
            ? "keyint=90:min-keyint=1:scenecut=0:bframes=0:repeat-headers=1:annexb=0:open-gop=0"
            : "keyint=1:min-keyint=1:scenecut=0:bframes=0:repeat-headers=1:annexb=0:open-gop=0",0),
            "Set closed IDR encoding");
        avCheck(avcodec_open2(codec.get(),enc,nullptr),"Open still encoder");
        frame->width=width;frame->height=height;frame->format=AV_PIX_FMT_YUV420P;
        ASEColor::tag(frame.get(),color);
        avCheck(av_frame_get_buffer(frame.get(),0),"Allocate still frame");
        sws.reset(sws_getContext(width,height,AV_PIX_FMT_BGR24,width,height,AV_PIX_FMT_YUV420P,
                                  SWS_BICUBIC,nullptr,nullptr,nullptr));
        require(bool(sws),"Cannot convert still image");
        require(ASEColor::toYuv(sws.get(),color),"Cannot configure still color conversion");
    }
    QByteArray encode(const QString& file,int index,Time pts,const cv::Mat* source,
                      bool independent,bool& key){
        if(cached!=index){
            const auto im=source?*source:ImageIOHelper::imreadUnicode(file);
            require(!im.empty()&&im.cols==width&&im.rows==height,"Smart Copy requires full-size, uncropped slide images");
            avCheck(av_frame_make_writable(frame.get()),"Prepare still frame");
            const uint8_t* data[4]={im.data,nullptr,nullptr,nullptr};int stride[4]={int(im.step),0,0,0};
            require(sws_scale(sws.get(),data,stride,0,height,frame->data,frame->linesize)==height,"Convert still");
            cached=index;
        }
        frame->pts=pts;frame->pict_type=independent?AV_PICTURE_TYPE_I:AV_PICTURE_TYPE_NONE;
        avCheck(avcodec_send_frame(codec.get(),frame.get()),"Send still frame");
        av_packet_unref(packet.get());
        avCheck(avcodec_receive_packet(codec.get(),packet.get()),"Receive low-delay frame");
        require(packet->pts==pts,"Still encoder changed PTS");
        const auto n=avccNals(packet->data,packet->size);
        key=hasType(n,5);
        require(key?(hasType(n,7)&&hasType(n,8)):(!independent&&hasType(n,1)),
                "Missing AVC picture or independent transition headers");
        QByteArray result(reinterpret_cast<const char*>(packet->data),packet->size);
        av_packet_unref(packet.get());
        require(avcodec_receive_packet(codec.get(),packet.get())==AVERROR(EAGAIN),"Still encoder buffered extra packets");
        return result;
    }
};
}

QString SmartCopyExporter::validateRetainedSlides(const TimelineData& timeline, const QString& slidesDir)
{
    // Match VideoExporter::buildSegments when a later duplicate pass moves
    // an earlier representative to trash. Missing canonical files still fail
    // closed: only an explicit gap authorizes skipping a capture.
    QMap<QString, QString> targets;
    for (const auto& event : timeline.events) {
        const auto it = timeline.resolutions.constFind(event.id);
        if (it != timeline.resolutions.constEnd() && it->state == "duplicate")
            targets.insert(event.initialFile, it->duplicateOf);
    }
    const QDir folder(slidesDir);
    for (const auto& event : timeline.events) {
        if (!std::isfinite(event.changeAt) || !std::isfinite(event.confirmedAt))
            return QStringLiteral("Invalid slide timestamp");
        const auto it = timeline.resolutions.constFind(event.id);
        QString name = event.initialFile;
        const bool duplicate = it != timeline.resolutions.constEnd() && it->state == "duplicate";
        if (it != timeline.resolutions.constEnd()) {
            if (it->state == "gap") continue;
            if (duplicate) name = it->duplicateOf;
            else if (it->state == "canonical") {
                if (!it->file.isEmpty()) name = it->file;
            } else return QStringLiteral("Unknown timeline event state");
        }
        QSet<QString> seen;
        for (;;) {
            if (name.isEmpty() || name == "." || name == ".." || name.contains('/') ||
                name.contains('\\') || QFileInfo(name).fileName() != name)
                return QStringLiteral("Invalid retained slide name in timeline: %1").arg(name);
            const QFileInfo file(folder.filePath(name));
            if (file.isFile()) break;
            if (seen.contains(name))
                return QStringLiteral("Circular slide reference in timeline: %1").arg(name);
            if (file.exists() || !duplicate || !targets.contains(name))
                return QStringLiteral("Smart Copy needs %1. Restore this file in the slides folder or extract again.").arg(name);
            seen.insert(name);
            name = targets.value(name);
        }
    }
    return {};
}

VideoExportResult SmartCopyExporter::exportFolder(const QString& slidesDir,const QString& outputPath,
    const VideoExportOptions& options,const VideoExporter::ProgressFn& progress,ScreenCapture* screen)
{
    VideoExportResult result;
    bool cancelled=false;
    auto report=[&](double f){if(progress&&!progress(std::clamp(f,0.,1.))){
        cancelled=true;throw std::runtime_error("Cancelled");}};
    try{
        require(options.targetHeight==0&&options.audioMode==VideoExportOptions::AudioMode::Copy,
                "Smart Copy requires original resolution and Copy original audio");
        require(options.crf>=0&&options.crf<=51&&options.repeatSeconds>=0,"Invalid export settings");
        require(!QFileInfo::exists(QDir(slidesDir).filePath("decode-issues.json")),"Smart Copy cannot certify corrupt source intervals; use explicitly marked slide export");
        TimelineData timeline;
        require(TimelineMetadata::load(slidesDir,timeline)&&!timeline.sourcePath.isEmpty(),"Missing source timeline");
        const QString source=QFileInfo(timeline.sourcePath).canonicalFilePath();
        require(!source.isEmpty(),"Recorded source video is unavailable");
        require(options.audioSourcePath.isEmpty()||QFileInfo(options.audioSourcePath).canonicalFilePath()==source,
                "Smart Copy uses the recorded video's original audio");
        auto in=openInput(source);
        require(in->start_time==0&&in->iformat&&std::strstr(in->iformat->name,"mp4"),
                "Smart Copy currently supports zero-origin MP4");
        int vi=-1;
        for(unsigned i=0;i<in->nb_streams;++i){
            const auto* p=in->streams[i]->codecpar;
            if(p->codec_type==AVMEDIA_TYPE_VIDEO){require(vi<0,"Multiple video streams unsupported");vi=int(i);}
            else require(p->codec_type==AVMEDIA_TYPE_AUDIO&&p->codec_id==AV_CODEC_ID_AAC,
                         "Only one H.264 video and optional AAC audio streams supported");
        }
        require(vi>=0,"No source video");
        if(screen)require(in->nb_streams==1 || !options.audioSourcePath.isEmpty(),
                          "Direct copy requires original size and original audio.");
        AVStream* v=in->streams[vi];const auto* p=v->codecpar;
        const AVRational tb=v->time_base,us{1,1000000};const Time duration=v->duration;
        require(p->codec_id==AV_CODEC_ID_H264&&p->codec_tag==MKTAG('a','v','c','1')&&
                (p->format==AV_PIX_FMT_YUV420P||p->format==AV_PIX_FMT_YUVJ420P)&&profileName(p->profile)&&p->width>0&&p->height>0&&
                p->width%2==0&&p->height%2==0&&p->field_order==AV_FIELD_PROGRESSIVE&&
                p->color_trc!=AVCOL_TRC_SMPTE2084&&p->color_trc!=AVCOL_TRC_ARIB_STD_B67&&
                ASEColor::parameters(p).supported&&(!p->sample_aspect_ratio.num||
                p->sample_aspect_ratio.num==p->sample_aspect_ratio.den),
                "Unsupported video format (need progressive, square-pixel SDR H.264 AVC1 yuv420p)");
#if LIBAVCODEC_VERSION_MAJOR >= 61
        require(!av_packet_side_data_get(p->coded_side_data,p->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX),
                "Rotated video unsupported");
#else
        require(!av_stream_get_side_data(v,AV_PKT_DATA_DISPLAYMATRIX,nullptr),"Rotated video unsupported");
#endif
        require(v->start_time==0&&duration>0&&tb.num==1&&tb.den>0&&
                std::abs(timeline.sourceStartTime)<1e-6&&
                std::abs(timeline.sourceDuration-double(duration)*av_q2d(tb))<1.,
                "Source/timeline clock differs");
        if(ASEColor::parameters(p).guessed)result.warnings<<QStringLiteral("Source color tags incomplete; using deterministic HD/SD matrix and pixel-format range defaults.");
        const auto id=MotionMap::identity(source,av_rescale_q(duration,tb,us));
        AnalysisRegions regions;
        require(AnalysisRegions::load(slidesDir,regions),"Invalid analysis regions");
        std::vector<MotionPlan::Range> marks;
        if(screen){
            require(!options.autoMotion && !screen->trimmed && screen->identity==id &&
                !(screen->review.freezeEnabled && !screen->review.freezes.empty()),
                "Direct video copy requires unchanged source, frame area and timing");
            marks=screen->streams;
        }else if(!options.autoMotion){
            const QString map=options.motionMapPath.isEmpty()?MotionMap::preferred(source,slidesDir):options.motionMapPath;
            QJsonObject oldRoi;
            if(!QFileInfo::exists(map)){result.errorCode="motion_map_missing";throw std::runtime_error("Cannot open motion-intervals.json: not found");}
            try{marks=MotionMap::load(map,id,&oldRoi);}catch(...){result.errorCode="motion_map_invalid";throw;}
            require(oldRoi==MotionMap::regionObject(regions),"Analysis areas changed since motion review; review the map again");
            result.motionMapPath=map;
        }else require(options.motionMapPath.isEmpty(),"Choose automatic analysis OR reviewed motion map");
        std::vector<SmartPlan::Range> keep;
        const auto params=parameters(p);
        ParameterState sourceState(params);
        std::vector<SmartPlan::Packet> stamps;
        Packet packet(av_packet_alloc());require(bool(packet),"Cannot allocate packet");
        int ret=0;
        while((ret=av_read_frame(in.get(),packet.get()))>=0){
            if(packet->stream_index==vi){
                require(!av_packet_get_side_data(packet.get(),AV_PKT_DATA_NEW_EXTRADATA,nullptr)&&
                        !av_packet_get_side_data(packet.get(),AV_PKT_DATA_PARAM_CHANGE,nullptr),"Changing AVC configuration unsupported");
                const auto n=avccNals(packet->data,packet->size);sourceState.inspect(n);
                const bool idr=hasType(n,5);
                require(!idr||(packet->flags&AV_PKT_FLAG_KEY),"Unmarked IDR");
                require(packet->pts!=AV_NOPTS_VALUE&&packet->dts!=AV_NOPTS_VALUE,"Missing video timestamp");
                stamps.push_back({packet->pts,packet->dts,packet->duration,idr});
                if(stamps.size()%256==0)report((options.autoMotion?.025:.1)*std::clamp(double(packet->pts)/duration,0.,1.));
            }
            av_packet_unref(packet.get());
        }
        require(ret==AVERROR_EOF,"Source packet scan failed");
        QStringList images;
        std::map<Time,int> slideTimes;
        if(screen){
            // Screen decisions refer to decoded source timestamps. No JPEG
            // is required, including after a rename, deletion or dedup pass.
            int index=0;
            for(const auto& frame:screen->frames){
                const Time t=av_rescale_q(frame.source,us,tb);
                require(frame.source==frame.output && t>=0 && t<duration &&
                        slideTimes.emplace(t,index++).second,"Invalid screen capture clock");
            }
            require(slideTimes.count(0),"Missing initial screen capture");
            size_t matched=0;
            for(const auto& stamp:stamps)matched+=slideTimes.count(stamp.pts);
            require(matched==slideTimes.size(),"Screen timestamps differ from source packets");
        }else{
            const auto slideError = validateRetainedSlides(timeline, slidesDir);
            if (!slideError.isEmpty()) throw std::runtime_error(slideError.toStdString());
            for(const auto& segment:VideoExporter::buildSegments(timeline,slidesDir)){
                if(segment.file.isEmpty())continue;
                require(QFileInfo(segment.file).fileName()==segment.file&&!segment.file.contains('/')&&!segment.file.contains('\\'),
                        "Unsafe slide name in timeline");
                require(std::isfinite(segment.start),"Invalid slide timestamp");
                const Time t=std::max<Time>(0,av_rescale_q(std::llround(segment.start*1e6),us,tb));
                if(t>=duration)continue;
                int index=images.indexOf(segment.file);
                if(index<0){index=int(images.size());images.append(segment.file);}
                slideTimes[t]=index;
            }
        }
        require(!stamps.empty(),"Source contains no video packets");
        const bool switching=sourceState.switched;
        if(switching&&!options.autoMotion){
            std::vector<Time> pts;for(const auto& stamp:stamps)pts.push_back(stamp.pts);
            verifyDecodedClock(source,pts,p->width,p->height,tb,[&](double){report(.1);return true;});
        }
        if(options.autoMotion){
            HardwareDecoder decoder;
            require(decoder.openVideo(source.toUtf8().toStdString(),false,false),"Cannot open CPU independent content verifier");
            qint64 span=0;require(decoder.motionVideoSpan(span)&&span==id.value("durationUs").toInteger(),"Automatic scan clock differs");
            const auto mapped=regions.toFrameSize(QSize(p->width,p->height));
            std::vector<int64_t> expectedRaw;expectedRaw.reserve(stamps.size());
            for(auto stamp:stamps)expectedRaw.push_back(av_rescale_q(stamp.pts,tb,us));
            ASEDecode::TimestampMatcher matcher(ASEDecode::normalizeExpectedTimestamps(std::move(expectedRaw),span));
            std::vector<int64_t> unmatched;
            std::vector<MotionPlan::Range> raw;
            size_t count=0;Time prev=0;bool previousDiff=true;
            int lastSlide=-2;cv::Mat still;
            const bool scanned=decoder.scanMotionFrames([&](const cv::Mat& frame,qint64 t){
                matcher.observe(t,&unmatched);
                if(count&&previousDiff&&t>prev)raw.push_back({std::max<Time>(0,prev-150000),std::min<Time>(span,t+150000)});
                const Time slot=stamps.empty()?0:av_rescale_q(t,us,tb);
                auto it=slideTimes.upper_bound(slot);
                const int slide=it==slideTimes.begin()?-1:std::prev(it)->second;
                if(slide!=lastSlide){
                    still.release();
                    if(slide>=0){
                        cv::Mat loaded=ImageIOHelper::imreadUnicode(QDir(slidesDir).filePath(images.at(slide)),cv::IMREAD_COLOR);
                        if(loaded.cols==frame.cols&&loaded.rows==frame.rows)still=mapped.comparisonImage(loaded).clone();
                    }
                    lastSlide=slide;
                }
                const cv::Mat comparison=mapped.comparisonImage(frame);
                previousDiff=still.empty()||comparison.size()!=still.size()||
                    ASEContent::differs(comparison.data,comparison.step,still.data,still.step,comparison.cols,comparison.rows);
                prev=t;++count;if(count%16==0)report(.025+.075*double(t)/span);return true;
            },p->width);
            matcher.finish(&unmatched);
            require(scanned&&count>0&&(matcher.expectedCount()==0||matcher.matchedCount()>0),"Independent full-decode scan did not cover all source presentation timestamps");
            for(auto missing:unmatched)raw.push_back({std::max<Time>(0,missing-150000),std::min<Time>(span,missing+150000)});
            if(previousDiff)raw.push_back({std::max<Time>(0,prev-150000),span});
            if(!matcher.expected().empty()&&matcher.expected().front()>0)raw.push_back({0,matcher.expected().front()});
            marks=MotionPlan::normalize(std::move(raw),span);
            QJsonArray intervals;for(auto r:marks)intervals.append(QJsonObject{{"startUs",qint64(r.start)},{"endUs",qint64(r.end)}});
            const QJsonObject document{{"version",1},{"source",id},{"analysisRegions",MotionMap::regionObject(regions)},
                {"reviewed",false},{"provenance","auto_conservative"},{"method","full-frame held-slide tile comparison v1"},{"scannedFrames",qint64(count)},{"intervals",intervals}};
            VideoExportTarget mapTarget(QDir(slidesDir).filePath("motion-auto.json"));
            require(mapTarget.isValid(),"Cannot stage automatic motion map");
            QFile f(mapTarget.stagedPath());const auto bytes=QJsonDocument(document).toJson();
            require(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.flush(),"Cannot write automatic motion map");f.close();
            QString error;require(mapTarget.publish(result.motionMapPath,error),"Cannot publish automatic motion map");
            result.warnings<<QString("Automatic unreviewed content scan: %1 frames, %2 retained intervals (CPU).").arg(count).arg(marks.size());
        }
        for(auto r:marks){
            const Time a=std::max<Time>(0,av_rescale_q_rnd(r.start,us,tb,screen?AV_ROUND_NEAR_INF:AV_ROUND_DOWN));
            const Time b=std::min<Time>(duration,av_rescale_q_rnd(r.end,us,tb,screen?AV_ROUND_NEAR_INF:AV_ROUND_UP));
            if(a<b)keep.push_back({a,b});
        }
        const auto plan=SmartPlan::build(stamps,duration,keep,std::move(slideTimes),
                                        screen?0:Time(options.repeatSeconds)*tb.den,screen!=nullptr);
        if(screen)require(!plan.copied.empty(),"No complete independent group of frames inside the video insert");
        report(.1);
        // Keep the requested output untouched until packet and clock validation succeeds.
        VideoExportTarget target(outputPath);
        if(!target.isValid())throw std::runtime_error((QStringLiteral("Cannot create temporary output: ")+target.errorString()).toStdString());
        const QString stagedPath=target.stagedPath();
        Output out;
        avCheck(avformat_alloc_output_context2(&out.p,nullptr,"mp4",stagedPath.toUtf8().constData()),"Create MP4");
        require(out.p,"Cannot allocate MP4");
        out.p->avoid_negative_ts=AVFMT_AVOID_NEG_TS_DISABLED;
        std::vector<std::unique_ptr<Digest>> original(in->nb_streams);
        for(unsigned i=0;i<in->nb_streams;++i){
            const AVStream* from=in->streams[i];AVStream* to=avformat_new_stream(out.p,nullptr);
            require(to,"Cannot allocate output stream");
            avCheck(avcodec_parameters_copy(to->codecpar,from->codecpar),"Copy codec parameters");
            to->time_base=from->time_base;to->disposition=from->disposition;
            av_dict_copy(&to->metadata,from->metadata,0);
            if(int(i)==vi)to->codecpar->codec_tag=MKTAG('a','v','c','3');
            original[i]=std::make_unique<Digest>();
        }
        std::unique_ptr<StillEncoder> still;
        if(std::any_of(plan.entries.begin(),plan.entries.end(),[](auto e){return !e.copy;}))
            still=std::make_unique<StillEncoder>(v,options.crf,screen!=nullptr);
        avCheck(avio_open(&out.p->pb,stagedPath.toUtf8().constData(),AVIO_FLAG_WRITE),"Open temporary MP4");
        AVDictionary* mux=nullptr;
        av_dict_set(&mux,"use_editlist","1",0);
        const int movieClock=ASEMp4::movieClock(source);
        av_dict_set_int(&mux,"movie_timescale",movieClock,0);
        av_dict_set(&mux,"video_track_timescale",QByteArray::number(tb.den).constData(),0);
        ret=avformat_write_header(out.p,&mux);av_dict_free(&mux);avCheck(ret,"Write MP4 header");
        for(unsigned i=0;i<in->nb_streams;++i)
            require(av_cmp_q(in->streams[i]->time_base,out.p->streams[i]->time_base)==0,"Muxer changed stream time base");
        auto input=openInput(source);
        require(input->nb_streams==in->nb_streams,"Source streams changed");
        Packet encoded(av_packet_alloc());require(bool(encoded),"Cannot allocate output packet");
        size_t k=0,frameIndex=0;
        ParameterState copyState(params);
        // A second demuxer provides original packets while render() advances
        // in presentation order. Stop only when the next selected screen image
        // is needed. No intermediate JPEGs or unbounded raw-frame cache.
        auto muxUntilNextImage=[&](const cv::Mat* image,size_t index){
            while(k==plan.entries.size() || !screen || plan.entries[k].copy ||
                      size_t(plan.entries[k].slide)==index){
                ret=av_read_frame(input.get(),packet.get());
                if(ret<0)break;
                const unsigned stream=unsigned(packet->stream_index);
                require(stream<original.size(),"Unexpected stream");
                if(int(stream)!=vi){
                    original[stream]->audio(*packet);
                    packet->pos=-1;avCheck(av_interleaved_write_frame(out.p,packet.get()),"Copy original audio");
                }else{
                    require(frameIndex<stamps.size(),"Source grew during scan");
                    const auto stamp=stamps[frameIndex++];
                    const auto n=avccNals(packet->data,packet->size);
                    copyState.inspect(n);
                    require(packet->pts==stamp.pts&&packet->dts==stamp.dts&&packet->duration==stamp.duration,
                            "Source timestamps changed");
                    if(k<plan.entries.size()&&packet->dts==plan.entries[k].dts){
                        const auto e=plan.entries[k++];
                        QByteArray bytes;
                        bool key=false;
                        if(e.copy){
                            original[stream]->video(*packet,n,switching?&copyState:nullptr);
                            // Restore the configuration active in THIS source GOP,
                            // even when an earlier GOP was replaced by stills.
                            if(stamp.idr)bytes=copyState.headers();
                            bytes.append(reinterpret_cast<const char*>(packet->data),packet->size);
                        }else{
                            const bool independent=!screen || k==1 || plan.entries[k-2].copy;
                            const auto file=screen ? QString() : QDir(slidesDir).filePath(images.at(e.slide));
                            bytes=still->encode(file,e.slide,e.pts,image,independent,key);
                        }
                        av_packet_unref(encoded.get());
                        require(bytes.size()<=std::numeric_limits<int>::max(),"Oversized packet");
                        avCheck(av_new_packet(encoded.get(),int(bytes.size())),"Allocate video packet");
                        std::memcpy(encoded->data,bytes.constData(),size_t(bytes.size()));
                        if(e.copy)avCheck(av_packet_copy_props(encoded.get(),packet.get()),"Copy video packet properties");
                        else if(key)encoded->flags=AV_PKT_FLAG_KEY;
                        encoded->pts=e.pts;encoded->dts=e.dts;
                        // MP4 sample durations advance DTS. With B-frames the last
                        // PTS can drift even though the decode clock ends exactly
                        // on the source duration. Preserve that final sample too.
                        encoded->duration=e.duration;
                        if(!e.copy && k==plan.entries.size() &&
                           (e.duration>duration || duration-e.duration+plan.entries.front().dts!=e.dts))
                            encoded->duration=duration-e.pts;
                        encoded->stream_index=vi;encoded->pos=-1;
                        avCheck(av_interleaved_write_frame(out.p,encoded.get()),"Write hybrid video");
                    }
                    if(frameIndex%256==0)report(.1+.65*double(frameIndex)/stamps.size());
                }
                av_packet_unref(packet.get());
            }
        };
        if(screen && still){
            const VideoExporter::ProgressFn poll=[&](double){
                report(.1+.65*double(frameIndex)/stamps.size());
                return true;
            };
            screen->render(source,[&](const cv::Mat& image,size_t index){
                if(k<plan.entries.size())muxUntilNextImage(&image,index);
            },poll);
        }else muxUntilNextImage(nullptr,0);
        require(ret==AVERROR_EOF&&k==plan.entries.size()&&frameIndex==stamps.size(),"Incomplete source copy");
        avCheck(av_write_trailer(out.p),"Finalize MP4");avCheck(avio_closep(&out.p->pb),"Close MP4");
        input.reset();report(.75);
        QList<quint32> audioTracks;for(unsigned i=0;i<in->nb_streams;++i)if(int(i)!=vi)audioTracks.append(quint32(in->streams[i]->id));
        ASEMp4::preserveAudio(source,stagedPath,audioTracks);
        auto check=openInput(stagedPath);
        require(check->nb_streams==in->nb_streams&&check->streams[vi]->duration==duration&&
                check->streams[vi]->start_time==0&&check->streams[vi]->codecpar->width==p->width&&
                check->streams[vi]->codecpar->height==p->height,"Output duration, geometry or stream count changed");
        std::vector<std::unique_ptr<Digest>> finalHashes(in->nb_streams);
        for(unsigned i=0;i<in->nb_streams;++i){
            require(av_cmp_q(in->streams[i]->time_base,check->streams[i]->time_base)==0&&
                    in->streams[i]->codecpar->codec_id==check->streams[i]->codecpar->codec_id,
                    "Output stream parameters changed");
            finalHashes[i]=std::make_unique<Digest>();
        }
        k=0;
        ParameterState verifiedState(params);
        while((ret=av_read_frame(check.get(),packet.get()))>=0){
            const unsigned stream=unsigned(packet->stream_index);
            require(stream<finalHashes.size(),"Unexpected output stream");
            if(int(stream)==vi){
                require(k<plan.entries.size(),"Unexpected video packet");
                const auto e=plan.entries[k++];
                require(packet->pts==e.pts&&packet->dts==e.dts,"Output video PTS/DTS changed");
                const auto n=avccNals(packet->data,packet->size);
                if(switching || screen)verifiedState.inspect(n,true);
                if(e.copy)finalHashes[stream]->video(*packet,n,switching?&verifiedState:nullptr);
                else if(!screen || k==1 || plan.entries[k-2].copy)
                    require(hasType(n,5)&&hasType(n,7)&&hasType(n,8),"Output still missing independent headers");
                if(k%256==0)report(.75+((switching || screen)?.12:.24)*double(k)/plan.entries.size());
            }else finalHashes[stream]->audio(*packet);
            av_packet_unref(packet.get());
        }
        require(ret==AVERROR_EOF&&k==plan.entries.size(),"Incomplete output video");
        for(unsigned i=0;i<in->nb_streams;++i)
            require(equalDigest(*original[i],*finalHashes[i]),int(i)==vi?"Copied video packet contents or timestamps differ":"Copied audio data, timestamps, duration or skip-samples metadata differ");
        for(unsigned i=0;i<in->nb_streams;++i)if(int(i)!=vi){
            if(check->streams[i]->start_time!=in->streams[i]->start_time||check->streams[i]->duration!=in->streams[i]->duration)throw std::runtime_error(QString("Copied audio stream clock differs: source %1/%2, result %3/%4").arg(in->streams[i]->start_time).arg(in->streams[i]->duration).arg(check->streams[i]->start_time).arg(check->streams[i]->duration).toStdString());
        }
        check.reset();
        if(switching || screen){
            std::vector<Time> pts;for(const auto& e:plan.entries)pts.push_back(e.pts);
            verifyDecodedClock(stagedPath,pts,p->width,p->height,tb,[&](double f){report(.87+.12*f);return true;});
            if(!screen)result.warnings<<QStringLiteral("Independent IDR parameter-set changes preserved; active headers, coded packets and full output decode verified.");
        }
        require(MotionMap::identity(source,id.value("durationUs").toInteger())==id,"Source changed during export");
        report(.99);
        QString publishError;
        if(!target.publish(result.outputPath,publishError))throw std::runtime_error(publishError.toStdString());
        result.ok=true;result.frames=int(plan.entries.size());result.durationSeconds=duration*av_q2d(tb);
        result.audioInfo=in->nb_streams>1?QStringLiteral("copied (AAC, all tracks)"):QStringLiteral("none");
        if(screen){
            screen->copiedFrames=original[vi]->count;
            for(const auto& r:plan.copied)
                screen->copied.push_back({av_rescale_q(r.start,tb,us),av_rescale_q(r.end,tb,us)});
            result.warnings<<QString("Video inserts: %1 frames copied directly, %2 encoded frames in the rest of the video.")
                .arg(screen->copiedFrames).arg(result.frames-screen->copiedFrames);
        }else{
            result.warnings<<QString("Smart Copy: %1 original video packets retained; ranges expanded to complete IDR GOPs. Packet content and PTS/DTS verified.")
                .arg(original[vi]->count);
            result.warnings<<QStringLiteral("Experimental AVC3 output: decoded-pixel equality and player compatibility must be tested separately.");
        }
        if(progress)progress(1.); // already committed; ignore a late cancel
    }catch(const std::exception& e){result.error=QString::fromUtf8(e.what());result.cancelled=cancelled;}
    return result;
}
