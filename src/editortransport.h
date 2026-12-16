#pragma once
#include "editorpreview.h"
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QVideoSink>
#include <QVideoFrame>
#include <QUrl>

namespace Editor {
// One media clock for sound, video and the moving cursor. The independent
// exact-frame decoder is used only while paused / drawing a freeze rectangle.
class Transport final : public QObject {
public:
    Transport(QWidget* parent, const QString& source, QSize frameSize, Time duration,
              const MotionMap::Review& review)
        : QObject(parent), source_(source), frameSize_(frameSize), duration_(duration), review_(review),
          audio_(parent), sink_(parent), player_(parent)
    {
        player_.setAudioOutput(&audio_);
        player_.setVideoSink(&sink_);
        connect(&player_, &QMediaPlayer::positionChanged, this, [this](qint64 ms) {
            if (active_ && positionChanged) positionChanged(std::clamp<Time>(ms * 1000, 0, duration_));
        });
        connect(&sink_, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame& frame) {
            if (!active_ || !frame.isValid() || !display) return;
            auto image = frame.toImage().scaled(1000, 600, Qt::KeepAspectRatio, Qt::FastTransformation)
                .convertToFormat(QImage::Format_RGB32);
            if (image.isNull()) return;
            // Do not wait for the lower-frequency positionChanged signal to update
            // the mask; each decoded frame carries its own presentation time.
            Time time = player_.position() * 1000;
            const auto pts = frame.startTime();
            if (pts >= 0 && pts < duration_) time = pts;
            std::vector<MotionMap::Freeze> visible;
            if (review_.freezeEnabled) {
                QPainter paint(&image);
                for (const auto& freeze : review_.freezes) {
                    if (time < freeze.range.start || time >= freeze.range.end) continue;
                    auto anchor = anchors_.find(freeze.range.start);
                    if (anchor == anchors_.end()) continue;
                    const auto r = freeze.rect;
                    const double sx = double(image.width()) / frameSize_.width(), sy = double(image.height()) / frameSize_.height();
                    const double ax = double(anchor->second.width()) / frameSize_.width(), ay = double(anchor->second.height()) / frameSize_.height();
                    paint.drawImage(QRectF(r.x()*sx,r.y()*sy,r.width()*sx,r.height()*sy),
                                    anchor->second,QRectF(r.x()*ax,r.y()*ay,r.width()*ax,r.height()*ay));
                    visible.push_back(freeze);
                }
            }
            display(image, visible);
        });
        connect(&player_, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus state) {
            if (state == QMediaPlayer::EndOfMedia && active_) {
                pause();
                if (ended) ended();
            } else if ((state == QMediaPlayer::LoadedMedia || state == QMediaPlayer::BufferedMedia) && pending_ && active_) {
                const Time here = *pending_;
                pending_.reset();
                player_.setPosition(here / 1000);
                player_.play();
            }
        });
        connect(&player_, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString& why) {
            pause();
            if (error) error(why);
        });
        player_.setSource(QUrl::fromLocalFile(source_));
    }
    ~Transport() override { close(); }
    std::function<void(Time)> positionChanged;
    std::function<void(QImage,const std::vector<MotionMap::Freeze>&)> display;
    std::function<void(bool)> stateChanged;
    std::function<void()> ended;
    std::function<void(const QString&)> error;
    bool active() const { return active_; }
    void pause() {
        pending_.reset();
        active_ = false;
        player_.pause();
        if (stateChanged) stateChanged(false);
    }
    void close() {
        // No callback should survive the editor window.
        if (closed_) return;
        closed_ = true;
        active_ = false;
        pending_.reset();
        disconnect(&player_, nullptr, this, nullptr);
        disconnect(&sink_, nullptr, this, nullptr);
        player_.stop();
        player_.setVideoSink(nullptr);
        player_.setAudioOutput(nullptr);
    }
    void play(Time time) {
        if (active_) return;
        if (player_.mediaStatus() == QMediaPlayer::InvalidMedia) {
            if (error) error(player_.errorString());
            return;
        }
        if (!prepareAnchors()) {
            if (error) error(UILanguage::text("Could not read the first frame of the freeze interval."));
            return;
        }
        active_ = true;
        if (stateChanged) stateChanged(true);
        if (player_.mediaStatus() == QMediaPlayer::LoadingMedia || player_.mediaStatus() == QMediaPlayer::NoMedia) {
            pending_ = time;
        } else {
            player_.setPosition(time / 1000);
            player_.play();
        }
    }
private:
    bool prepareAnchors() {
        if (!review_.freezeEnabled) return true;
        // Remove stale anchors when intervals are edited.
        for (auto it = anchors_.begin(); it != anchors_.end();) {
            const auto start = it->first;
            if (std::none_of(review_.freezes.begin(), review_.freezes.end(),
                [start](const auto& freeze){return freeze.range.start == start;})) it = anchors_.erase(it);
            else ++it;
        }
        HardwareDecoder decoder;
        bool opened = false;
        for (const auto& freeze : review_.freezes) {
            if (anchors_.count(freeze.range.start)) continue;
            if (!opened) { opened = decoder.openVideo(source_.toUtf8().toStdString(), false, false); if (!opened) return false; }
            cv::Mat frame;
            if (!decoder.previewFrame(double(freeze.range.start)/second, frame)) return false;
            anchors_.emplace(freeze.range.start, QImage(frame.data,frame.cols,frame.rows,int(frame.step),QImage::Format_BGR888)
                    .scaled(1000,600,Qt::KeepAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32));
        }
        return true;
    }
    QString source_;
    QSize frameSize_;
    Time duration_;
    const MotionMap::Review& review_;
    QAudioOutput audio_;
    QVideoSink sink_;
    QMediaPlayer player_;
    std::map<Time,QImage> anchors_;
    std::optional<Time> pending_;
    bool active_ = false, closed_ = false;
};
}
