#pragma once
#include <QString>
#include <vector>
#include <stdexcept>
#include <cmath>
#include <algorithm>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

namespace SyntheticScreen {
inline void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
inline void avcheck(int status, const char* message) { check(status >= 0, message); }
constexpr int W = 96, H = 64, FPS = 10, N = 40;

// A self-contained H.264 MP4; no ffmpeg executable or external media.
inline void makeSource(const QString& path, bool withAudio=false) {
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
    AVCodecContext* sound=nullptr;
    AVStream* soundStream=nullptr;
    if (withAudio) {
        const auto* aac=avcodec_find_encoder(AV_CODEC_ID_AAC);
        check(aac!=nullptr,"AAC encoder unavailable");
        sound=avcodec_alloc_context3(aac);
        soundStream=avformat_new_stream(out,nullptr);
        check(sound && soundStream,"AAC stream allocation");
        sound->sample_rate=48000;
        sound->sample_fmt=AV_SAMPLE_FMT_FLTP;
        av_channel_layout_default(&sound->ch_layout,1);
        sound->time_base={1,sound->sample_rate};
        sound->bit_rate=64000;
        if(out->oformat->flags & AVFMT_GLOBALHEADER)sound->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
        avcheck(avcodec_open2(sound,aac,nullptr),"AAC open");
        avcheck(avcodec_parameters_from_context(soundStream->codecpar,sound),"AAC parameters");
        soundStream->time_base=sound->time_base;
    }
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
    if(sound) {
        AVFrame* pcm=av_frame_alloc();
        check(pcm && sound->frame_size>0,"AAC sample allocation");
        pcm->nb_samples=sound->frame_size;
        pcm->format=sound->sample_fmt;
        pcm->sample_rate=sound->sample_rate;
        avcheck(av_channel_layout_copy(&pcm->ch_layout,&sound->ch_layout),"AAC layout");
        avcheck(av_frame_get_buffer(pcm,0),"AAC sample buffer");
        auto drainAudio=[&] {
            while(avcodec_receive_packet(sound,packet)>=0) {
                av_packet_rescale_ts(packet,sound->time_base,soundStream->time_base);
                packet->stream_index=soundStream->index;
                avcheck(av_interleaved_write_frame(out,packet),"AAC packet");
                av_packet_unref(packet);
            }
        };
        // Exactly four seconds of a low-volume synthetic tone. This checks
        // real media playback with an audio stream, not just a silent picture.
        const int total=N*sound->sample_rate/FPS;
        for(int i=0;i<total;i+=sound->frame_size) {
            avcheck(av_frame_make_writable(pcm),"AAC writable buffer");
            pcm->nb_samples=std::min(sound->frame_size,total-i);
            auto* values=reinterpret_cast<float*>(pcm->data[0]);
            for(int j=0;j<pcm->nb_samples;++j)
                values[j]=float(.08*std::sin(6.283185307179586*440*(i+j)/sound->sample_rate));
            pcm->pts=i;
            avcheck(avcodec_send_frame(sound,pcm),"AAC encode");drainAudio();
        }
        avcheck(avcodec_send_frame(sound,nullptr),"AAC flush");drainAudio();
        av_frame_free(&pcm);
        avcodec_free_context(&sound);
    }
    avcheck(av_write_trailer(out), "MP4 trailer");
    sws_freeContext(sws); av_packet_free(&packet); av_frame_free(&frame); avcodec_free_context(&enc);
    avio_closep(&out->pb); avformat_free_context(out);
}

}
