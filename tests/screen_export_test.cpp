#include "videoexporter.h"
#include "timelinemetadata.h"
#include "motionmap.h"

#include <QCoreApplication>
#include <QDir>
#include <QDataStream>
#include <QFile>
#include <QTemporaryDir>
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void avcheck(int status, const char* message) { check(status >= 0, message); }
constexpr int W = 96, H = 64, FPS = 10, N = 40;

// A self-contained H.264 MP4; no ffmpeg executable or external media.
void makeSource(const QString& path) {
    AVFormatContext* out = nullptr;
    avcheck(avformat_alloc_output_context2(&out, nullptr, "mp4", path.toUtf8().constData()), "MP4 context");
    check(out != nullptr, "MP4 context missing");
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    check(codec != nullptr, "H.264 encoder unavailable");
    AVStream* stream = avformat_new_stream(out, nullptr);
    AVCodecContext* enc = avcodec_alloc_context3(codec);
    check(stream && enc, "MP4 encoder allocation");
    enc->width = W; enc->height = H; enc->pix_fmt = AV_PIX_FMT_YUV420P;
    enc->time_base = AVRational{1, FPS}; enc->framerate = AVRational{FPS, 1};
    enc->gop_size = FPS; enc->max_b_frames = 0;
    if (out->oformat->flags & AVFMT_GLOBALHEADER) enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    AVDictionary* options = nullptr;
    av_dict_set(&options, "preset", "ultrafast", 0); av_dict_set(&options, "tune", "zerolatency", 0);
    avcheck(avcodec_open2(enc, codec, &options), "H.264 encoder open"); av_dict_free(&options);
    avcheck(avcodec_parameters_from_context(stream->codecpar, enc), "encoder parameters");
    stream->time_base = enc->time_base;
    avcheck(avio_open(&out->pb, path.toUtf8().constData(), AVIO_FLAG_WRITE), "MP4 open");
    avcheck(avformat_write_header(out, nullptr), "MP4 header");
    AVFrame* frame = av_frame_alloc(); AVPacket* packet = av_packet_alloc();
    check(frame && packet, "encoder buffers");
    frame->format = enc->pix_fmt; frame->width = W; frame->height = H;
    avcheck(av_frame_get_buffer(frame, 0), "encoder frame buffer");
    SwsContext* sws = sws_getContext(W, H, AV_PIX_FMT_BGR24, W, H, enc->pix_fmt,
                                     SWS_BILINEAR, nullptr, nullptr, nullptr);
    check(sws != nullptr, "encoder color conversion");
    auto drain = [&]() {
        while (avcodec_receive_packet(enc, packet) >= 0) {
            packet->duration=1;
            av_packet_rescale_ts(packet, enc->time_base, stream->time_base);
            packet->stream_index = stream->index;
            avcheck(av_interleaved_write_frame(out, packet), "MP4 packet");
            av_packet_unref(packet);
        }
    };
    std::vector<unsigned char> pixels(W * H * 3);
    for (int i = 0; i < N; ++i) {
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            auto* p = pixels.data() + (y * W + x) * 3;
            p[0] = p[1] = p[2] = i >= 30 ? 110 : 45;
            if (i >= 10 && i < 15 && x < 48 && y < 32) { p[0] = 15; p[1] = 15; p[2] = 230; }
            if (x >= 64 && y >= 32) {
                p[0] = i < 15 ? 220 : 15; p[1] = i < 15 ? 15 : 220; p[2] = i < 15 ? 15 : 220;
            }
        }
        avcheck(av_frame_make_writable(frame), "writable frame");
        const uint8_t* src[] = {pixels.data(), nullptr, nullptr, nullptr}; int lines[] = {W * 3, 0, 0, 0};
        check(sws_scale(sws, src, lines, 0, H, frame->data, frame->linesize) == H, "convert source frame");
        frame->pts = i; avcheck(avcodec_send_frame(enc, frame), "encode frame"); drain();
    }
    avcheck(avcodec_send_frame(enc, nullptr), "flush encoder"); drain();
    avcheck(av_write_trailer(out), "MP4 trailer");
    sws_freeContext(sws); av_packet_free(&packet); av_frame_free(&frame); avcodec_free_context(&enc);
    avio_closep(&out->pb); avformat_free_context(out);
}

// Feed the real resampler and AAC encoder three distinct tones. The middle
// second (880 Hz) must disappear. Measure decoded samples on both sides.
void writeTones(const QString& path) {
    constexpr int rate=48000, bytes=4*rate*2;
    QFile file(path);
    check(file.open(QIODevice::WriteOnly),"WAV output");
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF",4);out<<quint32(36+bytes);
    out.writeRawData("WAVEfmt ",8);
    out<<quint32(16)<<quint16(1)<<quint16(1)<<quint32(rate)<<quint32(rate*2)<<quint16(2)<<quint16(16);
    out.writeRawData("data",4);out<<quint32(bytes);
    for(int i=0;i<4*rate;i++){
        int hz=i<2*rate ? 440 : (i<3*rate ? 880 : 1320);
        out<<qint16(12000*std::sin(6.283185307179586*hz*i/rate));
    }
    check(out.status()==QDataStream::Ok,"Writing WAV failed");
}

void verifyTones(const QString& path) {
    AVFormatContext* fmt=nullptr;
    avcheck(avformat_open_input(&fmt,path.toUtf8().constData(),nullptr,nullptr),"Audio reopen");
    avcheck(avformat_find_stream_info(fmt,nullptr),"Audio info");
    int ai=av_find_best_stream(fmt,AVMEDIA_TYPE_AUDIO,-1,-1,nullptr,0);
    check(ai>=0,"No edited audio");
    auto* stream=fmt->streams[ai];
    check(stream->codecpar->codec_id==AV_CODEC_ID_AAC && stream->codecpar->sample_rate==48000,"Expected AAC");
    check(std::abs(stream->duration*av_q2d(stream->time_base)-3.0)<0.025,"Audio duration does not match cuts");
    const auto* codec=avcodec_find_decoder(AV_CODEC_ID_AAC);
    check(codec!=nullptr,"AAC decoder");
    auto* dec=avcodec_alloc_context3(codec);
    check(dec!=nullptr,"Audio allocation");
    avcheck(avcodec_parameters_to_context(dec,stream->codecpar),"Audio parameters");
    avcheck(avcodec_open2(dec,codec,nullptr),"Audio decoder");
    auto* pkt=av_packet_alloc();
    auto* frame=av_frame_alloc();
    check(pkt && frame,"Audio buffers");
    std::vector<float> samples;
    auto receive=[&]{
        while(avcodec_receive_frame(dec,frame)>=0){
            check(frame->format==AV_SAMPLE_FMT_FLTP,"Unexpected AAC sample format");
            const auto* channel=reinterpret_cast<const float*>(frame->data[0]);
            samples.insert(samples.end(),channel,channel+frame->nb_samples);
            av_frame_unref(frame);
        }
    };
    while(av_read_frame(fmt,pkt)>=0){
        if(pkt->stream_index==ai){avcheck(avcodec_send_packet(dec,pkt),"Audio packet");receive();}
        av_packet_unref(pkt);
    }
    avcheck(avcodec_send_packet(dec,nullptr),"Flush audio");receive();
    av_frame_free(&frame);av_packet_free(&pkt);avcodec_free_context(&dec);avformat_close_input(&fmt);
    check(samples.size()>=143000 && samples.size()<=146000,"Incorrect audio length");
    auto frequency=[&](int start){
        int crossings=0;
        for(int i=start;i<start+9600;++i)if(samples[i]<0 && samples[i+1]>=0)++crossings;
        return crossings*5;
    };
    check(std::abs(frequency(84000)-440)<20 && std::abs(frequency(98000)-1320)<20,
          "Audio boundary or clip order changed");
}

struct Decoded { double time; std::vector<unsigned char> rgb; };
std::vector<Decoded> decode(const QString& path) {
    AVFormatContext* input = nullptr;
    avcheck(avformat_open_input(&input, path.toUtf8().constData(), nullptr, nullptr), "open decoded output");
    avcheck(avformat_find_stream_info(input, nullptr), "read stream info");
    const int vi = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    check(vi >= 0, "missing output video");
    AVStream* stream = input->streams[vi];
    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    check(codec != nullptr, "missing video decoder");
    AVCodecContext* context = avcodec_alloc_context3(codec);
    check(context != nullptr, "decoder allocation");
    avcheck(avcodec_parameters_to_context(context, stream->codecpar), "decoder parameters");
    avcheck(avcodec_open2(context, codec, nullptr), "decoder open");
    AVPacket* packet = av_packet_alloc(); AVFrame* frame = av_frame_alloc();
    check(packet && frame, "decoder buffers");
    std::vector<Decoded> frames;
    auto receive = [&]() {
        while (avcodec_receive_frame(context, frame) >= 0) {
            check(frame->width == W && frame->height == H, "output dimensions changed");
            SwsContext* sws = sws_getContext(W, H, static_cast<AVPixelFormat>(frame->format), W, H,
                                             AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr, nullptr, nullptr);
            check(sws != nullptr, "color conversion");
            Decoded f{frame->best_effort_timestamp * av_q2d(stream->time_base), std::vector<unsigned char>(W * H * 3)};
            uint8_t* dst[] = {f.rgb.data(), nullptr, nullptr, nullptr}; int lines[] = {W * 3, 0, 0, 0};
            check(sws_scale(sws, frame->data, frame->linesize, 0, H, dst, lines) == H, "convert frame");
            sws_freeContext(sws); frames.push_back(std::move(f)); av_frame_unref(frame);
        }
    };
    while (av_read_frame(input, packet) >= 0) {
        if (packet->stream_index == vi) { avcheck(avcodec_send_packet(context, packet), "send packet"); receive(); }
        av_packet_unref(packet);
    }
    avcheck(avcodec_send_packet(context, nullptr), "flush decoder"); receive();
    av_frame_free(&frame); av_packet_free(&packet); avcodec_free_context(&context); avformat_close_input(&input);
    check(!frames.empty(), "no decoded frames"); return frames;
}
const Decoded& at(const std::vector<Decoded>& frames, double time) {
    auto it = std::upper_bound(frames.begin(), frames.end(), time,
        [](double t, const Decoded& f) { return t < f.time; });
    return it == frames.begin() ? frames.front() : *std::prev(it);
}
double difference(const Decoded& a, const Decoded& b, int x0, int y0, int x1, int y1) {
    double sum = 0; int count = 0;
    for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) for (int c = 0; c < 3; ++c) {
        const int pos = (y * W + x) * 3 + c;
        sum += std::abs(int(a.rgb[pos]) - int(b.rgb[pos])); ++count;
    }
    return sum / count;
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir tmp; check(tmp.isValid(), "temporary directory");
        const QString root = tmp.path(), source = root + "/synthetic.mp4", slides = root + "/slides";
        check(QDir().mkpath(slides), "slides directory"); makeSource(source);
        check(TimelineMetadata::setSource(slides, source, 4.0, 0.0), "timeline source");
        const auto original = decode(source);
        VideoExportOptions opt; opt.screenCapture = true; opt.applyReview = false;
        opt.audioMode = VideoExportOptions::AudioMode::Copy; opt.audioSourcePath = source;
        opt.targetHeight = 0; opt.crf = 20;
        const auto plainResult = VideoExporter::exportFolder(slides, root + "/plain.mp4", opt);
        if (!plainResult.ok) qCritical().noquote() << plainResult.error;
        check(plainResult.ok, "automatic screen export failed");
        const auto plain = decode(root + "/plain.mp4");
        check(difference(at(plain, 1.2), at(original, 1.2), 8, 8, 40, 24) < 30, "short menu lost");
        check(difference(at(plain, 3.5), at(original, 3.5), 8, 8, 40, 24) < 30, "static screen changed");

        MotionMap::Review review; review.frameSize = QSize(W, H); review.automatic = false;
        review.cutMode = MotionMap::CutMode::Exclude; review.output = {{2000000, 3000000}};
        review.freezeEnabled = true; review.freezes.push_back({{1000000, 2000000}, QRect(64, 32, 32, 32)});
        AnalysisRegions regions;
        const auto id = MotionMap::identity(source, 4000000);
        const auto map = MotionMap::sidecar(source);
        check(MotionMap::saveReview(map, id, MotionMap::regionObject(regions), review), "save review");
        opt.applyReview = true; opt.motionMapPath = map;
        const auto reviewedResult = VideoExporter::exportFolder(slides, root + "/reviewed.mp4", opt);
        if (!reviewedResult.ok) qCritical().noquote() << reviewedResult.error;
        check(reviewedResult.ok, "reviewed screen export failed");
        const auto reviewed = decode(root + "/reviewed.mp4");
        check(difference(at(reviewed, 1.7), at(original, 1.0), 72, 40, 88, 56) < 35, "camera freeze lost");
        check(difference(at(reviewed, 2.5), at(original, 3.5), 8, 8, 40, 24) < 30, "content after cut lost");
        check(difference(at(reviewed, 1.8), at(original, 1.8), 8, 8, 40, 24) < 30, "content before cut lost");
        check(reviewedResult.durationSeconds > 2.7 && reviewedResult.durationSeconds < 3.3, "cut duration incorrect");
        opt.audioSourcePath=root+"/audio.wav";
        writeTones(opt.audioSourcePath);
        const auto sound=VideoExporter::exportFolder(slides,root+"/joined.mp4",opt);
        if(!sound.ok)qCritical().noquote()<<sound.error;
        check(sound.ok,"AAC edit failed");
        verifyTones(sound.outputPath);
        opt.applyReview=false;
        opt.audioSourcePath=source;
        const auto cancelled=VideoExporter::exportFolder(slides,root+"/cancelled.mp4",opt,
            [](double p){return p<.4;});
        check(cancelled.cancelled && !QFileInfo::exists(root+"/cancelled.mp4"),"Cancel published a partial video");
        return 0;
    } catch (const std::exception& e) { qCritical() << e.what(); return 1; }
}
