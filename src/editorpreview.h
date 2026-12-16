#pragma once
#include "editorclock.h"
#include "uilanguage.h"
#include "hardwaredecoder.h"
#include "motionmap.h"
#include "cornerpreview.h"
#include <QWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QImage>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <cmath>

namespace Editor {
class PreviewCanvas final : public QWidget {
public:
    PreviewCanvas(QSize sourceSize, QWidget* parent) : QWidget(parent), sourceSize_(sourceSize)
    {
        setMinimumSize(320, 180);
        setFocusPolicy(Qt::StrongFocus);
        setToolTip(UILanguage::text("Space plays or pauses the video with sound. Use the arrows to navigate."));
    }

    void present(const QImage& image, const std::vector<MotionMap::Freeze>& visible)
    {
        image_ = image;
        visible_ = visible;
        if(drawing_ && !image.isNull() && !selection_.isValid() && !start_) {
            auto proposed=ASEScreen::suggestCamera(image);
            if(proposed.isValid()) {
                AnalysisRegions scale;
                scale.referenceSize=image.size();
                selection_=scale.scaledRect(proposed,sourceSize_);
                if(selectionChanged)selectionChanged();
            }
        }
        message_ = UILanguage::text("Preview unavailable at this position");
        update();
    }

    void drawArea(bool enabled)
    {
        drawing_ = enabled;
        start_.reset();
        selection_ = {};
        setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
        if (enabled) {
            image_ = {};
            message_ = UILanguage::text("Opening the first frame of the freeze interval…");
        }
        update();
    }

    QRect selection() const { return selection_; }
    std::function<void()> selectionChanged;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter paint(this);
        paint.fillRect(rect(), QColor("#171717"));
        if (image_.isNull()) {
            paint.setPen(Qt::white);
            paint.drawText(rect(), Qt::AlignCenter, message_);
            return;
        }
        paint.setRenderHint(QPainter::SmoothPixmapTransform);
        paint.drawImage(frame(), image_);
        paint.setPen(QPen(QColor("#ffc46b"), 2, Qt::DashLine));
        if (drawing_) {
            if (selection_.isValid()) {
                const auto area = toWidget(selection_);
                paint.fillRect(area, QColor(255, 195, 106, 45));
                paint.drawRect(area);
            }
        } else {
            for (const auto& freeze : visible_) paint.drawRect(toWidget(freeze.rect));
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (!drawing_ || event->button() != Qt::LeftButton || image_.isNull() ||
            !frame().contains(event->position())) return;
        start_ = event->position();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (start_) updateSelection(event->position());
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (!start_ || event->button() != Qt::LeftButton) return;
        updateSelection(event->position());
        start_.reset();
    }

private:
    QRectF frame() const
    {
        const auto size = image_.size().scaled(this->size(), Qt::KeepAspectRatio);
        return QRectF((width() - size.width()) / 2.0, (height() - size.height()) / 2.0,
                      size.width(), size.height());
    }

    QRectF toWidget(const QRect& rect) const
    {
        const auto bounds = frame();
        const double sx = bounds.width() / sourceSize_.width();
        const double sy = bounds.height() / sourceSize_.height();
        return QRectF(bounds.x() + rect.x() * sx, bounds.y() + rect.y() * sy,
                      rect.width() * sx, rect.height() * sy);
    }

    void updateSelection(QPointF end)
    {
        const auto bounds = frame();
        const auto area = QRectF(*start_, end).normalized().intersected(bounds);
        const double sx = sourceSize_.width() / bounds.width();
        const double sy = sourceSize_.height() / bounds.height();
        const int x0 = int(std::floor((area.left() - bounds.left()) * sx));
        const int y0 = int(std::floor((area.top() - bounds.top()) * sy));
        const int x1 = int(std::ceil((area.right() - bounds.left()) * sx));
        const int y1 = int(std::ceil((area.bottom() - bounds.top()) * sy));
        selection_ = area.width() >= 3 && area.height() >= 3
            ? QRect(x0, y0, x1 - x0, y1 - y0).intersected(QRect(QPoint(), sourceSize_)) : QRect();
        if (selectionChanged) selectionChanged();
        update();
    }

    const QSize sourceSize_;
    QImage image_;
    QString message_ = UILanguage::text("Opening preview…");
    std::vector<MotionMap::Freeze> visible_;
    bool drawing_ = false;
    std::optional<QPointF> start_;
    QRect selection_;
};

// Use one decoder and discard stale seek results during scrubbing.
class Preview {
public:
    Preview(const QString& source, QSize sourceSize,
            std::function<void(QImage, const std::vector<MotionMap::Freeze>&)> display)
        : sourceSize_(sourceSize), display_(std::move(display))
    {
        worker_ = std::thread([this, source] {
            const bool ready = decoder_.openVideo(source.toUtf8().toStdString(), false, false);
            std::map<Time, QImage> anchors;
            while (!stop_) {
                Request request;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    wake_.wait(lock, [&] { return stop_ || pending_; });
                    if (stop_) break;
                    request = std::move(*pending_);
                    pending_.reset();
                }
                QImage image;
                if (ready) {
                    image = frame(request.time);
                    if (!image.isNull() && !request.freezes.empty()) {
                        QPainter paint(&image);
                        for (const auto& freeze : request.freezes) {
                            if (stop_ || request.serial != serial_) break;
                            if (anchors.find(freeze.range.start) == anchors.end()) {
                                if (anchors.size() >= 8) anchors.clear();
                                anchors.emplace(freeze.range.start, frame(freeze.range.start));
                            }
                            const auto& anchor = anchors.at(freeze.range.start);
                            if (anchor.isNull()) continue;
                            const double sx = double(image.width()) / sourceSize_.width();
                            const double sy = double(image.height()) / sourceSize_.height();
                            const auto rect = freeze.rect;
                            const QRectF target(rect.x() * sx, rect.y() * sy, rect.width() * sx, rect.height() * sy);
                            paint.drawImage(target, anchor, target);
                        }
                    }
                }
                if (!stop_) QMetaObject::invokeMethod(&callbacks_, [this, request, image] {
                    if (stop_ || request.serial != serial_) return;
                    busy_ = false;
                    display_(image, request.freezes);
                }, Qt::QueuedConnection);
            }
        });
    }

    ~Preview()
    {
        stop_ = true;
        decoder_.requestCancellation();
        wake_.notify_all();
        worker_.join();
    }

    bool busy() const { return busy_; }

    void seek(Time time, std::vector<MotionMap::Freeze> freezes)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ = Request{time, ++serial_, std::move(freezes)};
        busy_ = true;
        wake_.notify_one();
    }

private:
    QImage frame(Time time)
    {
        cv::Mat frame;
        if (!decoder_.previewFrame(double(time) / second, frame)) return {};
        return QImage(frame.data, frame.cols, frame.rows, int(frame.step), QImage::Format_BGR888)
            .scaled(1000, 600, Qt::KeepAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_RGB32);
    }

    struct Request {
        Time time = 0;
        quint64 serial = 0;
        std::vector<MotionMap::Freeze> freezes;
    };

    QObject callbacks_;
    const QSize sourceSize_;
    std::function<void(QImage, const std::vector<MotionMap::Freeze>&)> display_;
    HardwareDecoder decoder_;
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> busy_{false};
    std::atomic<quint64> serial_{0};
    std::optional<Request> pending_;
};

}
