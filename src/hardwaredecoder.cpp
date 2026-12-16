#include "hardwaredecoder.h"
#include "colorconversion.h"
#include "memoryoptimizer.h"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <cctype>

// Static member initialization
bool HardwareDecoder::s_ffmpegInitialized = false;

HardwareDecoder::HardwareDecoder()
    : m_formatContext(nullptr)
    , m_codecContext(nullptr)
    , m_codec(nullptr)
    , m_swsContext(nullptr)
    , m_frame(nullptr)
    , m_frameRGB(nullptr)
    , m_packet(nullptr)
    , m_useHardwareAcceleration(false)
    , m_hwDeviceType(AV_HWDEVICE_TYPE_NONE)
    , m_hwDeviceContext(nullptr)
    , m_hwFrame(nullptr)
    , m_videoStreamIndex(-1)
    , m_samplingStrategy(SamplingStrategy::UseAllIFrames)
    , m_buffer(nullptr)
    , m_bufferSize(0)
    , m_shouldCancel(false)
{
    initializeFFmpeg();
}

HardwareDecoder::~HardwareDecoder()
{
    close();
}

void HardwareDecoder::initializeFFmpeg()
{
    if (!s_ffmpegInitialized) {
        // Initialize FFmpeg (not needed in newer versions, but safe to call)
        s_ffmpegInitialized = true;
    }
}

bool HardwareDecoder::openVideo(const std::string& videoPath, bool analyzeProperties, bool preferHardware)
{
    close(); // Clean up any previous state

    // Reset cancellation flag
    m_shouldCancel = false;

    // Allocate format context
    m_formatContext = avformat_alloc_context();
    if (!m_formatContext) {
        m_lastError = "Could not allocate format context";
        return false;
    }

    // Set up interrupt callback to allow cancellation
    m_formatContext->interrupt_callback.callback = interruptCallback;
    m_formatContext->interrupt_callback.opaque = this;

    // Open input file
    if (avformat_open_input(&m_formatContext, videoPath.c_str(), nullptr, nullptr) < 0) {
        m_lastError = "Could not open video file: " + videoPath;
        return false;
    }

    // Retrieve stream information
    if (avformat_find_stream_info(m_formatContext, nullptr) < 0) {
        m_lastError = "Could not find stream information";
        return false;
    }

    // Find video stream
    m_videoStreamIndex = -1;
    for (unsigned int i = 0; i < m_formatContext->nb_streams; i++) {
        if (m_formatContext->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            m_videoStreamIndex = i;
            break;
        }
    }

    if (m_videoStreamIndex == -1) {
        m_lastError = "Could not find video stream";
        return false;
    }

    // Get codec parameters
    AVCodecParameters* codecParams = m_formatContext->streams[m_videoStreamIndex]->codecpar;

    // Find decoder
    m_codec = avcodec_find_decoder(codecParams->codec_id);
    if (!m_codec) {
        m_lastError = "Unsupported codec";
        return false;
    }

    // Allocate codec context
    m_codecContext = avcodec_alloc_context3(m_codec);
    if (!m_codecContext) {
        m_lastError = "Could not allocate codec context";
        return false;
    }

    // Copy codec parameters to context
    if (avcodec_parameters_to_context(m_codecContext, codecParams) < 0) {
        m_lastError = "Could not copy codec parameters";
        return false;
    }

    // Fill video info
    m_videoInfo.width = codecParams->width;
    m_videoInfo.height = codecParams->height;
    m_videoInfo.codecName = m_codec->name;

    // Calculate duration
    if (m_formatContext->duration != AV_NOPTS_VALUE) {
        m_videoInfo.duration = (double)m_formatContext->duration / AV_TIME_BASE;
    } else {
        m_videoInfo.duration = 0.0;
    }
    m_videoInfo.startTime = m_formatContext->start_time != AV_NOPTS_VALUE
        ? (double)m_formatContext->start_time / AV_TIME_BASE
        : 0.0;

    // Calculate frame rate
    AVRational frameRate = m_formatContext->streams[m_videoStreamIndex]->r_frame_rate;
    if (frameRate.den != 0) {
        m_videoInfo.frameRate = (double)frameRate.num / frameRate.den;
    } else {
        m_videoInfo.frameRate = 25.0; // Default fallback
    }

    // Allocate frames and packet before a real hardware decode/transfer probe
    m_frame = av_frame_alloc();
    m_frameRGB = av_frame_alloc();
    m_packet = av_packet_alloc();

    if (!m_frame || !m_frameRGB || !m_packet) {
        m_lastError = "Could not allocate frames or packet";
        return false;
    }

    std::string requested=m_requestedBackend;
    std::transform(requested.begin(),requested.end(),requested.begin(),[](unsigned char c){return char(std::tolower(c));});
    m_backendDiagnostic.clear();
    const bool hardwareRequested=preferHardware&&requested!="cpu";
    bool hardwareOk=false;
    if(hardwareRequested){
        hardwareOk=setupHardwareDecoder();
        if(!hardwareOk&&requested!="auto"&&!m_allowCpuFallback){
            m_lastError="Requested video decoder "+m_requestedBackend+" failed initialization or real frame decode: "+m_backendDiagnostic;return false;
        }
    }
    if(!hardwareOk){
        avcodec_free_context(&m_codecContext);av_buffer_unref(&m_hwDeviceContext);av_frame_free(&m_hwFrame);
        m_codecContext=avcodec_alloc_context3(m_codec);
        if(!m_codecContext||avcodec_parameters_to_context(m_codecContext,codecParams)<0||!setupSoftwareDecoder()){
            m_lastError="Could not setup CPU decoder";return false;
        }
        m_hwDeviceType=AV_HWDEVICE_TYPE_NONE;
        if(hardwareRequested)m_backendDiagnostic="CPU fallback: "+m_backendDiagnostic;
        else m_backendDiagnostic="CPU explicitly selected";
    }
    // A real probe reads packets; rewind before further analysis or extraction.
    const auto* stream=m_formatContext->streams[m_videoStreamIndex];
    if(av_seek_frame(m_formatContext,m_videoStreamIndex,stream->start_time==AV_NOPTS_VALUE?0:stream->start_time,AVSEEK_FLAG_BACKWARD)<0){
        m_lastError="Cannot rewind decoder after probe";return false;
    }
    avcodec_flush_buffers(m_codecContext);

    // Analyze video properties
    if (analyzeProperties) {
        m_videoInfo.avgIFrameInterval = analyzeIFrameIntervals();
        m_videoInfo.isScreenRecording = detectScreenRecording();
    }

    return true;
}

std::vector<qint64> HardwareDecoder::indexedKeyframeTimes() const
{
    std::vector<qint64> times;
    if(!m_formatContext || m_videoStreamIndex<0)return times;
    auto* stream=m_formatContext->streams[m_videoStreamIndex];
    const auto origin=stream->start_time;
    if(origin==AV_NOPTS_VALUE)return times;
    const auto count=avformat_index_get_entries_count(stream);
    for(int i=0;i<count;++i) {
        const auto* entry=avformat_index_get_entry(stream,i);
        if(!entry || !(entry->flags&AVINDEX_KEYFRAME) || entry->timestamp<origin)continue;
        times.push_back(av_rescale_q(entry->timestamp-origin,stream->time_base,AVRational{1,1000000}));
    }
    std::sort(times.begin(),times.end());times.erase(std::unique(times.begin(),times.end()),times.end());
    return times;
}

bool HardwareDecoder::previewFrame(double seconds, cv::Mat& result)
{
    result.release();
    if (!m_formatContext || !m_codecContext || m_videoStreamIndex < 0 ||
        !std::isfinite(seconds)) return false;
    seconds = std::max(0.0, seconds);
    if (m_videoInfo.duration > 0.0)
        seconds = std::min(seconds, std::max(0.0, m_videoInfo.duration - 0.000001));
    const auto* stream = m_formatContext->streams[m_videoStreamIndex];
    const double unit = av_q2d(stream->time_base);
    if (!(unit > 0.0)) return false;
    const double origin = stream->start_time != AV_NOPTS_VALUE
        ? double(stream->start_time) * unit : m_videoInfo.startTime;
    const double target = origin + seconds;
    const int64_t seek = static_cast<int64_t>(std::llround(target / unit));
    if (av_seek_frame(m_formatContext, m_videoStreamIndex, seek, AVSEEK_FLAG_BACKWARD) < 0) {
        m_lastError = "Could not seek to preview time";
        return false;
    }
    avcodec_flush_buffers(m_codecContext);
    bool done=false;
    const auto onFrame = [&](AVFrame* frame) {
        if (done) return;
        const double ts = frameTimestampSeconds(frame);
        if(ts > target + 0.000001 && !result.empty()){done=true;return;}
        convertFrameToMat(frame, result);
        if(ts < 0.0 || ts + 0.000001 >= target)done=true;
    };
    while (!m_shouldCancel && !done) {
        const int ret = av_read_frame(m_formatContext, m_packet);
        if (ret < 0) {
            sendPacketAndDrain(nullptr, onFrame);
            break;
        }
        if (m_packet->stream_index == m_videoStreamIndex)
            sendPacketAndDrain(m_packet, onFrame);
        av_packet_unref(m_packet);
    }
    if (result.empty()) m_lastError = "No preview frame found at the requested time";
    return !result.empty();
}

std::vector<AVHWDeviceType> HardwareDecoder::getPreferredHardwareDeviceTypes()
{
    std::vector<AVHWDeviceType> deviceTypes;

#ifdef __APPLE__
    // macOS: Prefer VideoToolbox
    deviceTypes.push_back(AV_HWDEVICE_TYPE_VIDEOTOOLBOX);
#elif defined(_WIN32) || defined(_WIN64)
    // Windows: Prefer D3D11VA, fallback to DXVA2
    deviceTypes.push_back(AV_HWDEVICE_TYPE_D3D11VA);
    deviceTypes.push_back(AV_HWDEVICE_TYPE_DXVA2);
#elif defined(__linux__)
    // Linux: Prefer VAAPI, fallback to VDPAU
    deviceTypes.push_back(AV_HWDEVICE_TYPE_VAAPI);
    deviceTypes.push_back(AV_HWDEVICE_TYPE_VDPAU);
#endif

    // CUDA is available on all platforms (if NVIDIA GPU present)
    deviceTypes.push_back(AV_HWDEVICE_TYPE_CUDA);

    return deviceTypes;
}

bool HardwareDecoder::setupHardwareDecoder()
{
    auto devices=getPreferredHardwareDeviceTypes();
    std::string requested=m_requestedBackend;
    std::transform(requested.begin(),requested.end(),requested.begin(),[](unsigned char c){return char(std::tolower(c));});
    if(requested!="auto"){
        const auto device=av_hwdevice_find_type_by_name(requested.c_str());
        devices.clear();if(device!=AV_HWDEVICE_TYPE_NONE)devices.push_back(device);
    }
    const auto* stream=m_formatContext->streams[m_videoStreamIndex];
    for(auto device:devices){
        if(m_shouldCancel)return false;
        avcodec_free_context(&m_codecContext);av_buffer_unref(&m_hwDeviceContext);av_frame_free(&m_hwFrame);
        m_codecContext=avcodec_alloc_context3(m_codec);m_useHardwareAcceleration=false;
        if(!m_codecContext||avcodec_parameters_to_context(m_codecContext,stream->codecpar)<0)return false;
        const char* name=av_hwdevice_get_type_name(device);
        const std::string label=name?name:"unknown";
        m_backendDiagnostic+=label+": ";
        if(!tryHardwareDeviceType(device)){m_backendDiagnostic+="; ";continue;}
        m_hwDeviceType=device;m_useHardwareAcceleration=true;
        const int64_t origin=stream->start_time==AV_NOPTS_VALUE?0:stream->start_time;
        if(av_seek_frame(m_formatContext,m_videoStreamIndex,origin,AVSEEK_FLAG_BACKWARD)<0){
            m_backendDiagnostic+="seek failed; ";continue;
        }
        avcodec_flush_buffers(m_codecContext);
        bool valid=false;
        auto inspect=[&](AVFrame* frame){
            cv::Mat rgb;
            if(frame->hw_frames_ctx&&!(frame->flags&AV_FRAME_FLAG_CORRUPT)&&!frame->decode_error_flags&&convertFrameToMat(frame,rgb)&&!rgb.empty())valid=true;
        };
        for(int packets=0;packets<512&&!valid&&!m_shouldCancel;++packets){
            int ret=av_read_frame(m_formatContext,m_packet);
            if(ret<0){if(ret==AVERROR_EOF)sendPacketAndDrain(nullptr,inspect);break;}
            bool ok=true;if(m_packet->stream_index==m_videoStreamIndex)ok=sendPacketAndDrain(m_packet,inspect);
            av_packet_unref(m_packet);if(!ok)break;
        }
        if(valid){m_backendDiagnostic+="hardware frame and transfer verified";return true;}
        m_backendDiagnostic+="no valid hardware frame; ";
    }
    m_useHardwareAcceleration=false;
    if(m_backendDiagnostic.empty())m_backendDiagnostic="Requested backend unavailable in this FFmpeg build";
    return false;
}

bool HardwareDecoder::tryHardwareDeviceType(AVHWDeviceType deviceType)
{
    const auto fail=[this](const char* stage,int code){
        m_backendDiagnostic+=stage;
        if(code<0){
            char error[AV_ERROR_MAX_STRING_SIZE]={};
            av_strerror(code,error,sizeof(error));
            m_backendDiagnostic+=" ("+std::to_string(code)+": "+std::string(error)+")";
        }
        return false;
    };
    m_requestedPixelFormat=AV_PIX_FMT_NONE;
    for(int i=0;;++i){
        const auto* config=avcodec_get_hw_config(m_codec,i);
        if(!config)break;
        if((config->methods&AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)&&config->device_type==deviceType){
            m_requestedPixelFormat=config->pix_fmt;break;
        }
    }
    if(m_requestedPixelFormat==AV_PIX_FMT_NONE)
        return fail("no compatible hardware configuration in this FFmpeg decoder",0);
    const int deviceRc=av_hwdevice_ctx_create(&m_hwDeviceContext,deviceType,nullptr,nullptr,0);
    if(deviceRc<0)return fail("hardware device creation failed",deviceRc);
    m_codecContext->hw_device_ctx=av_buffer_ref(m_hwDeviceContext);
    if(!m_codecContext->hw_device_ctx)return fail("cannot reference hardware device",AVERROR(ENOMEM));
    m_codecContext->opaque=this;
    m_codecContext->get_format=[](AVCodecContext* c,const AVPixelFormat* formats)->AVPixelFormat{
        const auto* self=static_cast<HardwareDecoder*>(c->opaque);
        for(auto p=formats;*p!=AV_PIX_FMT_NONE;++p)if(*p==self->m_requestedPixelFormat)return *p;
        return AV_PIX_FMT_NONE; // do not silently decode on CPU while claiming hardware
    };
    const int codecRc=avcodec_open2(m_codecContext,m_codec,nullptr);
    if(codecRc<0)return fail("hardware codec open failed",codecRc);
    m_hwFrame=av_frame_alloc();
    if(!m_hwFrame)return fail("cannot allocate hardware frame",AVERROR(ENOMEM));
    return true;
}

bool HardwareDecoder::setupSoftwareDecoder()
{
    // Open codec with software decoding
    if (avcodec_open2(m_codecContext, m_codec, nullptr) < 0) {
        return false;
    }

    m_useHardwareAcceleration = false;
    return true;
}

bool HardwareDecoder::isHardwareAccelerationAvailable()
{
    // Try to detect any available hardware acceleration
    std::vector<AVHWDeviceType> deviceTypes = getPreferredHardwareDeviceTypes();

    // If we have any preferred device types for this platform, assume hardware acceleration is available
    // Actual availability will be checked when trying to create the device context
    return !deviceTypes.empty();
}

std::string HardwareDecoder::getHardwareAccelerationMethod() const
{
    if (!m_useHardwareAcceleration) {
        return "Software";
    }

    const char* typeName = av_hwdevice_get_type_name(m_hwDeviceType);
    if (typeName) {
        return std::string(typeName);
    }

    return "Unknown";
}

double HardwareDecoder::analyzeIFrameIntervals(int maxFramesToAnalyze)
{
    if (!m_formatContext || m_videoStreamIndex < 0) {
        return 2.0; // Default fallback
    }

    std::vector<double> iFrameTimestamps;
    AVPacket* packet = av_packet_alloc();
    int framesAnalyzed = 0;

    // Save current position
    int64_t currentPos = avio_tell(m_formatContext->pb);

    // Seek to beginning
    av_seek_frame(m_formatContext, m_videoStreamIndex, 0, AVSEEK_FLAG_BACKWARD);

    while (av_read_frame(m_formatContext, packet) >= 0 &&
           (maxFramesToAnalyze == 0 || framesAnalyzed < maxFramesToAnalyze)) {

        if (packet->stream_index == m_videoStreamIndex) {
            // Check if this is an I-frame (keyframe)
            if (packet->flags & AV_PKT_FLAG_KEY) {
                double timestamp = (double)packet->pts * av_q2d(m_formatContext->streams[m_videoStreamIndex]->time_base);
                iFrameTimestamps.push_back(timestamp);
            }
            framesAnalyzed++;
        }
        av_packet_unref(packet);
    }

    av_packet_free(&packet);

    // Restore position
    avio_seek(m_formatContext->pb, currentPos, SEEK_SET);

    // Calculate average interval
    if (iFrameTimestamps.size() < 2) {
        return 2.0; // Default fallback
    }

    double totalInterval = 0.0;
    for (size_t i = 1; i < iFrameTimestamps.size(); i++) {
        totalInterval += iFrameTimestamps[i] - iFrameTimestamps[i-1];
    }

    return totalInterval / (iFrameTimestamps.size() - 1);
}

bool HardwareDecoder::detectScreenRecording()
{
    // Heuristics for screen recording detection:
    // 1. Common screen recording resolutions
    // 2. Specific codecs often used for screen recording
    // 3. Frame rate patterns

    // Check for common screen recording resolutions
    bool commonScreenRes = (
        (m_videoInfo.width == 1920 && m_videoInfo.height == 1080) ||
        (m_videoInfo.width == 2560 && m_videoInfo.height == 1440) ||
        (m_videoInfo.width == 3840 && m_videoInfo.height == 2160) ||
        (m_videoInfo.width == 1280 && m_videoInfo.height == 720) ||
        (m_videoInfo.width == 1366 && m_videoInfo.height == 768) ||
        (m_videoInfo.width == 1440 && m_videoInfo.height == 900)
    );

    // Check for screen recording codecs
    bool screenRecordingCodec = (
        m_videoInfo.codecName == "h264" ||
        m_videoInfo.codecName == "hevc" ||
        m_videoInfo.codecName == "prores"
    );

    // Check frame rate (screen recordings often use 30fps or 60fps)
    bool typicalFrameRate = (
        std::abs(m_videoInfo.frameRate - 30.0) < 1.0 ||
        std::abs(m_videoInfo.frameRate - 60.0) < 1.0 ||
        std::abs(m_videoInfo.frameRate - 25.0) < 1.0
    );

    // Check I-frame interval (screen recordings often have regular I-frame intervals)
    bool regularIFrames = (m_videoInfo.avgIFrameInterval > 0.5 && m_videoInfo.avgIFrameInterval < 10.0);

    // Combine heuristics
    int score = 0;
    if (commonScreenRes) score++;
    if (screenRecordingCodec) score++;
    if (typicalFrameRate) score++;
    if (regularIFrames) score++;

    return score >= 2; // Require at least 2 indicators
}

HardwareDecoder::SamplingStrategy HardwareDecoder::analyzeIFrameDistribution()
{
    double interval = m_videoInfo.avgIFrameInterval;

    if (interval >= 4.0) {
        return SamplingStrategy::UseAllIFramesWarn;
    } else if (interval >= 1.6 && interval <= 1.9) {
        return SamplingStrategy::UseAllIFrames;
    } else if (interval >= 1.0 && interval <= 1.5) {
        return SamplingStrategy::SkipEveryOtherI;
    } else {
        return SamplingStrategy::UseAllIFrames;
    }
}

int HardwareDecoder::extractFramesIntelligent(const FrameCallback& frameCallback,
                                            const ProgressCallback& progressCallback,
                                            double targetInterval)
{
    if (!m_formatContext || !m_codecContext || !frameCallback) {
        m_lastError = "Video not opened or invalid callback";
        return -1;
    }

    // Determine sampling strategy
    m_samplingStrategy = analyzeIFrameDistribution();

    // Seek to beginning
    av_seek_frame(m_formatContext, m_videoStreamIndex, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codecContext);

    int frameCount = 0;
    int iFrameCount = 0;
    bool skipNext = false;

    while (av_read_frame(m_formatContext, m_packet) >= 0) {
        if (m_packet->stream_index == m_videoStreamIndex) {
            // Check if this is an I-frame
            bool isIFrame = (m_packet->flags & AV_PKT_FLAG_KEY);

            if (isIFrame) {
                // Apply sampling strategy
                bool shouldDecode = true;

                switch (m_samplingStrategy) {
                    case SamplingStrategy::SkipEveryOtherI:
                        shouldDecode = !skipNext;
                        skipNext = !skipNext;
                        break;
                    case SamplingStrategy::UseAllIFrames:
                    case SamplingStrategy::UseAllIFramesWarn:
                        shouldDecode = true;
                        break;
                }

                if (shouldDecode) {
                    // Decode the I-frame
                    if (avcodec_send_packet(m_codecContext, m_packet) >= 0) {
                        AVFrame* targetFrame = m_useHardwareAcceleration ? m_hwFrame : m_frame;

                        if (avcodec_receive_frame(m_codecContext, targetFrame) >= 0) {
                            cv::Mat mat;

                            if (convertFrameToMat(targetFrame, mat)) {
                                double timestamp = (double)m_packet->pts *
                                    av_q2d(m_formatContext->streams[m_videoStreamIndex]->time_base);

                                frameCallback(mat, timestamp, frameCount);
                                frameCount++;

                                // Progress callback
                                if (progressCallback && m_videoInfo.duration > 0) {
                                    double progress = (timestamp / m_videoInfo.duration) * 100.0;
                                    progressCallback(timestamp, m_videoInfo.duration, progress);
                                }
                            }
                        }
                    }
                }
                iFrameCount++;
            }
        }
        av_packet_unref(m_packet);
    }

    return frameCount;
}

int HardwareDecoder::extractFramesAtInterval(const FrameCallback& frameCallback,
                                           const ProgressCallback& progressCallback,
                                           double intervalSeconds)
{
    if (!m_formatContext || !m_codecContext || !frameCallback) {
        m_lastError = "Video not opened or invalid callback";
        return -1;
    }

    // Seek to beginning
    av_seek_frame(m_formatContext, m_videoStreamIndex, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codecContext);

    int frameCount = 0;
    double nextTargetTime = 0.0;

    while (av_read_frame(m_formatContext, m_packet) >= 0) {
        if (m_packet->stream_index == m_videoStreamIndex) {
            double timestamp = (double)m_packet->pts *
                av_q2d(m_formatContext->streams[m_videoStreamIndex]->time_base);

            if (timestamp >= nextTargetTime) {
                // Decode this frame
                if (avcodec_send_packet(m_codecContext, m_packet) >= 0) {
                    AVFrame* targetFrame = m_useHardwareAcceleration ? m_hwFrame : m_frame;

                    if (avcodec_receive_frame(m_codecContext, targetFrame) >= 0) {
                        cv::Mat mat;

                        if (convertFrameToMat(targetFrame, mat)) {
                            frameCallback(mat, timestamp, frameCount);
                            frameCount++;
                            nextTargetTime += intervalSeconds;

                            // Progress callback
                            if (progressCallback && m_videoInfo.duration > 0) {
                                double progress = (timestamp / m_videoInfo.duration) * 100.0;
                                progressCallback(timestamp, m_videoInfo.duration, progress);
                            }
                        }
                    }
                }
            }
        }
        av_packet_unref(m_packet);
    }

    return frameCount;
}

int HardwareDecoder::extractFramesInChunks(const ChunkReadyCallback& chunkCallback,
                                         const ProgressCallback& progressCallback,
                                         int chunkSize,
                                         double targetInterval)
{
    if (!m_formatContext || !m_codecContext || !chunkCallback) {
        m_lastError = "Video not opened or invalid callback";
        return -1;
    }

    if (chunkSize <= 0) {
        m_lastError = "Invalid chunk size";
        return -1;
    }

    // Determine sampling strategy
    m_samplingStrategy = analyzeIFrameDistribution();

    // Seek to beginning
    m_decodeIssues.clear(); m_decodeIncomplete=false;
    const auto* stream=m_formatContext->streams[m_videoStreamIndex];
    const int64_t seek=stream->start_time==AV_NOPTS_VALUE?0:stream->start_time;
    if(av_seek_frame(m_formatContext,m_videoStreamIndex,seek,AVSEEK_FLAG_BACKWARD)<0) {
        m_lastError="Cannot seek to start of video";return -1;
    }
    avcodec_flush_buffers(m_codecContext);

    int totalFrameCount = 0;
    bool skipNext = false;
    std::vector<cv::Mat> currentChunk;
    std::vector<double> currentTimestamps;
    int chunkStartOffset = 0;
    double lastTimestamp=m_videoInfo.startTime;
    ASEDecode::Coverage coverage(lastTimestamp);
    unsigned nalLengthBytes=0;
    const auto* par=stream->codecpar;
    if(par->extradata&&par->extradata_size>=5&&par->extradata[0]==1&&par->codec_id==AV_CODEC_ID_H264)
        nalLengthBytes=(par->extradata[4]&3)+1;
    else if(par->extradata&&par->extradata_size>=23&&par->extradata[0]==1&&par->codec_id==AV_CODEC_ID_HEVC)
        nalLengthBytes=(par->extradata[21]&3)+1;
    bool eof=false;
    int failures=0;

    auto onFrame = [&](AVFrame* frame) {
        const int64_t pts=frame->best_effort_timestamp!=AV_NOPTS_VALUE?frame->best_effort_timestamp:frame->pts;
        const double timestamp=pts==AV_NOPTS_VALUE?std::numeric_limits<double>::quiet_NaN():pts*av_q2d(stream->time_base);
        cv::Mat mat;
        if((frame->flags&AV_FRAME_FLAG_CORRUPT)||frame->decode_error_flags||!convertFrameToMat(frame,mat)) {
            coverage.fault(timestamp,"Corrupt frame or pixel conversion failed");return;
        }
        if(!coverage.observe(timestamp))return;
        lastTimestamp=timestamp;failures=0;

        // A full chunk is only handed over once another frame exists, so the
        // final chunk is always the one flagged isLastChunk (even when the
        // frame count is an exact multiple of chunkSize).
        if (currentChunk.size() >= static_cast<size_t>(chunkSize)) {
            chunkCallback(currentChunk, currentTimestamps, chunkStartOffset, false);
            chunkStartOffset = totalFrameCount;
            currentChunk.clear();
            currentTimestamps.clear();
        }

        currentChunk.push_back(std::move(mat));
        currentTimestamps.push_back(timestamp);
        totalFrameCount++;

        if (progressCallback && m_videoInfo.duration > 0) {
            double progress = std::clamp(((timestamp-m_videoInfo.startTime) / m_videoInfo.duration) * 100.0,0.0,99.9);
            progressCallback(timestamp, m_videoInfo.duration, progress);
        }
    };

    while (true) {
        // Check for cancellation before reading next frame
        if (m_shouldCancel) {
            m_lastError = "Operation cancelled by user";
            return -1;
        }

        int ret = av_read_frame(m_formatContext, m_packet);
        if (ret < 0) {
            // Check if it was cancelled or EOF
            if (m_shouldCancel) {
                m_lastError = "Operation cancelled by user";
                return -1;
            }
            eof=ret==AVERROR_EOF;
            break; // distinguish read failure from normal EOF
        }
        // Validate packet framing before the demuxer's KEY flag: corrupt IDR
        // NALs may be returned with that flag cleared. This reads headers only
        // and does not change the keyframe sampling strategy for clean media.
        if(m_packet->stream_index==m_videoStreamIndex&&
           ((m_packet->flags&AV_PKT_FLAG_CORRUPT)||(nalLengthBytes&&
             (m_packet->size<=0||!ASEDecode::validLengthPrefixedNals(m_packet->data,
                 static_cast<std::size_t>(m_packet->size),nalLengthBytes))))){
            const int64_t pts=m_packet->pts!=AV_NOPTS_VALUE?m_packet->pts:m_packet->dts;
            const double t=pts==AV_NOPTS_VALUE?std::numeric_limits<double>::quiet_NaN():pts*av_q2d(stream->time_base);
            coverage.fault(t,"Corrupt video packet or invalid length-prefixed NAL framing");
            av_packet_unref(m_packet);
            if(++failures>=8)break;
            continue;
        }
        if (m_packet->stream_index == m_videoStreamIndex && (m_packet->flags & AV_PKT_FLAG_KEY)) {
            // Apply sampling strategy
            bool shouldDecode = true;
            if (m_samplingStrategy == SamplingStrategy::SkipEveryOtherI) {
                shouldDecode = !skipNext;
                skipNext = !skipNext;
            }

            if (shouldDecode||coverage.active()) {
                const auto pts=m_packet->pts;
                const double t=pts==AV_NOPTS_VALUE?std::numeric_limits<double>::quiet_NaN():pts*av_q2d(stream->time_base);
                coverage.expect(t);
                if((m_packet->flags&AV_PKT_FLAG_CORRUPT)||!sendPacketAndDrain(m_packet,onFrame)){
                    coverage.losePending("Failed to decode selected keyframe");
                    avcodec_flush_buffers(m_codecContext);
                    if(++failures>=8){av_packet_unref(m_packet);break;}
                }
            }
        }
        av_packet_unref(m_packet);
    }

    // Flush frames still buffered inside the decoder (otherwise the last
    // keyframes of the video are silently lost).
    if(!sendPacketAndDrain(nullptr,onFrame))coverage.losePending("Decoder drain failed");
    coverage.finish(std::max(lastTimestamp,m_videoInfo.startTime+m_videoInfo.duration),eof);
    m_decodeIssues=coverage.issues();m_decodeIncomplete=coverage.incomplete();

    if (m_shouldCancel) {
        m_lastError = "Operation cancelled by user";
        return -1;
    }

    // Handle remaining frames in the last chunk
    if (!currentChunk.empty()) {
        chunkCallback(currentChunk, currentTimestamps, chunkStartOffset, true); // Mark as last chunk
    }

    return totalFrameCount;
}

bool HardwareDecoder::sendPacketAndDrain(const AVPacket* packet, const std::function<void(AVFrame*)>& onFrame)
{
    AVFrame* targetFrame = m_useHardwareAcceleration ? m_hwFrame : m_frame;

    int ret = avcodec_send_packet(m_codecContext, packet);
    while (ret == AVERROR(EAGAIN)) {
        // Decoder output is full: read frames out, then retry the send
        bool drained = false;
        while (avcodec_receive_frame(m_codecContext, targetFrame) >= 0) {
            onFrame(targetFrame);
            drained = true;
        }
        if (!drained) {
            break;
        }
        ret = avcodec_send_packet(m_codecContext, packet);
    }
    if (ret < 0 && ret != AVERROR_EOF) {
        return false;
    }

    while (true) {
        ret = avcodec_receive_frame(m_codecContext, targetFrame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return true;
        }
        if (ret < 0) {
            return false;
        }
        onFrame(targetFrame);
    }
}

double HardwareDecoder::frameTimestampSeconds(const AVFrame* frame) const
{
    int64_t ts = frame->best_effort_timestamp;
    if (ts == AV_NOPTS_VALUE) {
        ts = frame->pts;
    }
    if (ts == AV_NOPTS_VALUE) {
        return -1.0;
    }
    return static_cast<double>(ts) * av_q2d(m_formatContext->streams[m_videoStreamIndex]->time_base);
}

bool HardwareDecoder::convertFrameToMat(AVFrame* frame, cv::Mat& mat)
{
    if (!frame) {
        return false;
    }

    AVFrame* sourceFrame = frame;

    // Hardware surfaces must be copied to system memory first. Decide by the
    // frame itself: a hardware decoder can still return software frames.
    if (frame->hw_frames_ctx) {
        av_frame_unref(m_frame);
        if (av_hwframe_transfer_data(m_frame, frame, 0) < 0 ||
            av_frame_copy_props(m_frame, frame) < 0) {
            m_lastError = "Cannot transfer hardware frame and its color metadata";
            return false;
        }
        sourceFrame = m_frame;
    }

    // Re-created automatically if the size or pixel format changes mid-stream
    m_swsContext = sws_getCachedContext(
        m_swsContext,
        sourceFrame->width, sourceFrame->height, (AVPixelFormat)sourceFrame->format,
        sourceFrame->width, sourceFrame->height, AV_PIX_FMT_BGR24,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_swsContext) {
        return false;
    }

    const auto spec=ASEColor::frame(sourceFrame,m_formatContext->streams[m_videoStreamIndex]->codecpar);
    if (!ASEColor::toBgr(m_swsContext,spec)) {
        m_lastError = "Unsupported color matrix/transfer or color conversion error";
        return false;
    }
    if(spec.guessed) m_colorAssumed=true;

    // Convert straight into the Mat's own buffer (no intermediate copy)
    mat.create(sourceFrame->height, sourceFrame->width, CV_8UC3);
    uint8_t* dstData[4] = { mat.data, nullptr, nullptr, nullptr };
    int dstLinesize[4] = { static_cast<int>(mat.step[0]), 0, 0, 0 };
    return sws_scale(m_swsContext, sourceFrame->data, sourceFrame->linesize, 0, sourceFrame->height,
                     dstData, dstLinesize)==sourceFrame->height;
}

bool HardwareDecoder::convertFrameToFrameBuffer(AVFrame* frame, FrameBuffer& frameBuffer)
{
    cv::Mat image;
    if(!convertFrameToMat(frame,image) || !image.isContinuous()) return false;
    const size_t dataSize=image.total()*image.elemSize();
    auto* alignedData=static_cast<uint8_t*>(AlignedAllocator::allocate(dataSize,32));
    if(!alignedData) return false;
    std::memcpy(alignedData,image.data,dataSize);
    frameBuffer=FrameBuffer(alignedData,image.rows,image.cols,CV_8UC3,dataSize);
    return frameBuffer.isValid();
}

int HardwareDecoder::extractFramesOptimized(const FrameBufferCallback& frameCallback,
                                           const ProgressCallback& progressCallback,
                                           double targetInterval)
{
    if (!m_formatContext || !m_codecContext || !frameCallback) {
        m_lastError = "Video not opened or invalid callback";
        return -1;
    }

    // Determine sampling strategy
    m_samplingStrategy = analyzeIFrameDistribution();

    // Seek to beginning
    av_seek_frame(m_formatContext, m_videoStreamIndex, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codecContext);

    int totalFrameCount = 0;
    int iFrameCount = 0;
    bool skipNext = false;

    while (av_read_frame(m_formatContext, m_packet) >= 0) {
        if (m_packet->stream_index == m_videoStreamIndex) {
            // Check if this is an I-frame
            bool isIFrame = (m_packet->flags & AV_PKT_FLAG_KEY);

            if (isIFrame) {
                // Apply sampling strategy
                bool shouldDecode = true;

                switch (m_samplingStrategy) {
                    case SamplingStrategy::SkipEveryOtherI:
                        shouldDecode = !skipNext;
                        skipNext = !skipNext;
                        break;
                    case SamplingStrategy::UseAllIFrames:
                    case SamplingStrategy::UseAllIFramesWarn:
                        shouldDecode = true;
                        break;
                }

                if (shouldDecode) {
                    // Decode the I-frame
                    if (avcodec_send_packet(m_codecContext, m_packet) >= 0) {
                        AVFrame* targetFrame = m_useHardwareAcceleration ? m_hwFrame : m_frame;

                        if (avcodec_receive_frame(m_codecContext, targetFrame) >= 0) {
                            FrameBuffer frameBuffer;

                            if (convertFrameToFrameBuffer(targetFrame, frameBuffer)) {
                                // Calculate timestamp
                                double timestamp = (double)m_packet->pts *
                                    av_q2d(m_formatContext->streams[m_videoStreamIndex]->time_base);

                                // Call frame callback with zero-copy FrameBuffer
                                frameCallback(std::move(frameBuffer), timestamp, totalFrameCount);

                                // Progress callback
                                if (progressCallback && m_videoInfo.duration > 0) {
                                    double progress = (timestamp / m_videoInfo.duration) * 100.0;
                                    progressCallback(timestamp, m_videoInfo.duration, progress);
                                }

                                totalFrameCount++;
                            }
                        }
                    }
                }
                iFrameCount++;
            }
        }
        av_packet_unref(m_packet);
    }

    return totalFrameCount;
}

int HardwareDecoder::extractFramesInChunksOptimized(const OptimizedChunkReadyCallback& chunkCallback,
                                                   const ProgressCallback& progressCallback,
                                                   int chunkSize,
                                                   double targetInterval)
{
    if (!m_formatContext || !m_codecContext || !chunkCallback) {
        m_lastError = "Video not opened or invalid callback";
        return -1;
    }

    if (chunkSize <= 0) {
        m_lastError = "Invalid chunk size";
        return -1;
    }

    // Determine sampling strategy
    m_samplingStrategy = analyzeIFrameDistribution();

    // Seek to beginning
    av_seek_frame(m_formatContext, m_videoStreamIndex, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codecContext);

    int totalFrameCount = 0;
    int iFrameCount = 0;
    bool skipNext = false;
    std::vector<FrameBuffer> currentChunk;
    std::vector<double> currentTimestamps;
    currentChunk.reserve(chunkSize); // Pre-allocate to avoid reallocations
    currentTimestamps.reserve(chunkSize);
    int chunkStartOffset = 0;

    while (av_read_frame(m_formatContext, m_packet) >= 0) {
        if (m_packet->stream_index == m_videoStreamIndex) {
            // Check if this is an I-frame
            bool isIFrame = (m_packet->flags & AV_PKT_FLAG_KEY);

            if (isIFrame) {
                // Apply sampling strategy
                bool shouldDecode = true;

                switch (m_samplingStrategy) {
                    case SamplingStrategy::SkipEveryOtherI:
                        shouldDecode = !skipNext;
                        skipNext = !skipNext;
                        break;
                    case SamplingStrategy::UseAllIFrames:
                    case SamplingStrategy::UseAllIFramesWarn:
                        shouldDecode = true;
                        break;
                }

                if (shouldDecode) {
                    // Decode the I-frame
                    if (avcodec_send_packet(m_codecContext, m_packet) >= 0) {
                        AVFrame* targetFrame = m_useHardwareAcceleration ? m_hwFrame : m_frame;

                        if (avcodec_receive_frame(m_codecContext, targetFrame) >= 0) {
                            FrameBuffer frameBuffer;

                            if (convertFrameToFrameBuffer(targetFrame, frameBuffer)) {
                                double timestamp = 0.0;
                                if (m_packet->pts != AV_NOPTS_VALUE) {
                                    timestamp = (double)m_packet->pts *
                                        av_q2d(m_formatContext->streams[m_videoStreamIndex]->time_base);
                                }

                                // Add FrameBuffer + timestamp to current chunk (move semantics)
                                currentChunk.emplace_back(std::move(frameBuffer));
                                currentTimestamps.push_back(timestamp);

                                // Progress callback
                                if (progressCallback && m_videoInfo.duration > 0) {
                                    double progress = (timestamp / m_videoInfo.duration) * 100.0;
                                    progressCallback(timestamp, m_videoInfo.duration, progress);
                                }

                                totalFrameCount++;

                                // Check if chunk is full
                                if (currentChunk.size() >= static_cast<size_t>(chunkSize)) {
                                    // Call chunk callback with current chunk (move semantics)
                                    chunkCallback(std::move(currentChunk), std::move(currentTimestamps),
                                                  chunkStartOffset, false);

                                    // Prepare for next chunk
                                    chunkStartOffset = totalFrameCount;
                                    currentChunk.clear();
                                    currentTimestamps.clear();
                                    currentChunk.reserve(chunkSize); // Re-reserve capacity
                                    currentTimestamps.reserve(chunkSize);
                                }
                            }
                        }
                    }
                }
                iFrameCount++;
            }
        }
        av_packet_unref(m_packet);
    }

    // Handle remaining frames in the last chunk
    if (!currentChunk.empty()) {
        chunkCallback(std::move(currentChunk), std::move(currentTimestamps),
                      chunkStartOffset, true); // Mark as last chunk
    }

    return totalFrameCount;
}

void HardwareDecoder::close()
{
    // Free frames
    if (m_frame) {
        av_frame_free(&m_frame);
    }
    if (m_frameRGB) {
        av_frame_free(&m_frameRGB);
    }
    if (m_hwFrame) {
        av_frame_free(&m_hwFrame);
    }

    // Free packet
    if (m_packet) {
        av_packet_free(&m_packet);
    }

    // Free conversion context
    if (m_swsContext) {
        sws_freeContext(m_swsContext);
        m_swsContext = nullptr;
    }

    // Free buffer
    if (m_buffer) {
        av_free(m_buffer);
        m_buffer = nullptr;
    }

    // Free codec context
    if (m_codecContext) {
        avcodec_free_context(&m_codecContext);
    }

    // Free format context
    if (m_formatContext) {
        avformat_close_input(&m_formatContext);
    }

    // Free hardware device context
    if (m_hwDeviceContext) {
        av_buffer_unref(&m_hwDeviceContext);
    }

    // Reset state
    m_videoStreamIndex = -1;
    m_useHardwareAcceleration = false;
    m_bufferSize = 0;
    m_colorAssumed = false;
    m_lastError.clear();
    m_shouldCancel = false;
}

void HardwareDecoder::requestCancellation()
{
    m_shouldCancel = true;
}

void HardwareDecoder::resetCancellation()
{
    m_shouldCancel = false;
}

int HardwareDecoder::interruptCallback(void* ctx)
{
    HardwareDecoder* decoder = static_cast<HardwareDecoder*>(ctx);
    if (decoder && decoder->m_shouldCancel) {
        return 1; // Return non-zero to interrupt FFmpeg operations
    }
    return 0; // Return 0 to continue
}