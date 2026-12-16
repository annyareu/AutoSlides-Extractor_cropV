#include "uilanguage.h"
#include "motionreview.h"
#include "editmarksdialog.h"
#include <QScrollBar>
#include "motionmap.h"
#include "hardwaredecoder.h"
#include "screenanalysis.h"
#include "cornerpreview.h"
#include <QCoreApplication>
#include <QImage>
#include <cmath>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

using MotionPlan::Range;
using MotionPlan::Time;

namespace {
constexpr Time second = 1000000;

QString stamp(Time time)
{
    const auto ms = time / 1000;
    return QString("%1:%2:%3.%4").arg(qlonglong(ms / 3600000), 2, 10, QChar('0'))
        .arg(qlonglong(ms / 60000 % 60), 2, 10, QChar('0'))
        .arg(qlonglong(ms / 1000 % 60), 2, 10, QChar('0'))
        .arg(qlonglong(ms % 1000), 3, 10, QChar('0'));
}

QString rangeLabel(Range range)
{
    return stamp(range.start) + " – " + stamp(range.end);
}

class Timeline final : public QWidget {
public:
    Timeline(std::vector<Range>& marks, Time duration, QColor color, QWidget* parent)
        : QWidget(parent), marks_(marks), duration_(duration), color_(color)
    {
        setMinimumHeight(38);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setToolTip(UILanguage::text("Click to seek or select. Drag to add a range or move its edges."));
    }

    std::function<void(Time)> seek;
    std::function<void()> changed;
    std::function<void()> activated;

    int selected() const { return selected_; }
    void setWindow(Time first, Time last) { window_ = {first, last}; update(); }
    void position(Time time) { position_ = time; update(); }
    void select(int mark) { selected_ = mark; update(); }

    void display(std::vector<Range> colored, bool showMarks = true)
    {
        colored_ = std::move(colored);
        showMarks_ = showMarks;
        if (!showMarks) selected_ = -1;
        update();
    }

    void store(Range range, int replace = -1)
    {
        if (replace < 0) marks_.push_back(range);
        else marks_[replace] = range;
        normalizeAndSelect(range.start);
    }

    void remove()
    {
        if (selected_ < 0 || selected_ >= int(marks_.size())) return;
        marks_.erase(marks_.begin() + selected_);
        select(-1);
        changed();
    }

    void clear()
    {
        marks_.clear();
        select(-1);
        changed();
    }

    void jump(bool forward)
    {
        if (!showMarks_) {
            if (forward) {
                for (auto r : colored_) if (r.start > position_) { seek(r.start); return; }
            } else {
                for (auto i=colored_.rbegin(); i!=colored_.rend(); ++i)
                    if (i->start < position_) { seek(i->start); return; }
            }
            return;
        }
        if (forward) {
            for (int i = 0; i < int(marks_.size()); ++i) {
                if (marks_[i].start > position_) { select(i); seek(marks_[i].start); return; }
            }
        } else {
            for (int i = int(marks_.size()) - 1; i >= 0; --i) {
                if (marks_[i].start < position_) { select(i); seek(marks_[i].start); return; }
            }
        }
    }

    std::optional<Range> selectedRange() const
    {
        if (selected_ < 0 || selected_ >= int(marks_.size())) return {};
        return marks_[selected_];
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter paint(this);
        paint.fillRect(rect(), palette().base());
        paint.fillRect(6, 9, std::max(1, width() - 12), 20, palette().mid());
        for (auto range : colored_)
            paint.fillRect(rectangle(range), color_);
        if (showMarks_) {
            for (int i = 0; i < int(marks_.size()); ++i) {
                const auto range = (dragging_ && edge_ && i == selected_) ? *dragging_ : marks_[i];
                paint.setPen(QPen(i == selected_ ? QColor("#ffc46b") : palette().text().color(), 2));
                paint.drawLine(x(range.start), 7, x(range.start), 31);
                paint.drawLine(x(range.end), 7, x(range.end), 31);
                if (i == selected_) paint.drawRect(rectangle(range).adjusted(0, -2, 0, 2));
            }
        }
        if (dragging_) {
            paint.fillRect(rectangle(*dragging_), QColor(255, 195, 106, 95));
            paint.setPen(QPen(QColor("#ffc46b"), 2));
            paint.drawRect(rectangle(*dragging_).adjusted(0, -2, 0, 2));
        }
        const int cursor = x(position_);
        paint.setPen(QPen(QColor("#151515"), 4));
        paint.drawLine(cursor, 3, cursor, 35);
        paint.setPen(QPen(Qt::white, 2));
        paint.drawLine(cursor, 3, cursor, 35);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        if (activated) activated();
        pressedX_ = qRound(event->position().x());
        origin_ = time(pressedX_);
        int mark = -1;
        edge_ = 0;
        if (showMarks_) {
            int best = 6;
            for (int i = 0; i < int(marks_.size()); ++i) {
                const auto range = marks_[i];
                if (!edge_ && origin_ >= range.start && origin_ < range.end) mark = i;
                for (int edge : {-1, 1}) {
                    const int distance = std::abs(pressedX_ - x(edge < 0 ? range.start : range.end));
                    if (distance < best) { best = distance; mark = i; edge_ = edge; }
                }
            }
        }
        select(mark);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!(event->buttons() & Qt::LeftButton)) return;
        const int px = qRound(event->position().x());
        if (!dragging_ && std::abs(px - pressedX_) < 4) return;
        const Time target = time(px);
        Range range{std::min(origin_, target), std::max(origin_, target)};
        if (edge_ && selected_ >= 0) {
            range = marks_[selected_];
            if (edge_ < 0) {
                const auto first = selected_ > 0 ? marks_[selected_ - 1].end : Time(0);
                range.start = std::clamp(target, first, range.end - 1);
            } else {
                const auto last = selected_ + 1 < int(marks_.size()) ? marks_[selected_ + 1].start : duration_;
                range.end = std::clamp(target, range.start + 1, last);
            }
        }
        dragging_ = range;
        update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        if (dragging_ && dragging_->end > dragging_->start) {
            const auto range = *dragging_;
            store(range, edge_ ? selected_ : -1);
            seek(edge_ > 0 ? range.end : range.start);
        } else {
            seek(origin_);
        }
        dragging_.reset();
        edge_ = 0;
        update();
    }

private:
    void normalizeAndSelect(Time start)
    {
        marks_ = MotionPlan::normalize(std::move(marks_), duration_);
        for (int i = 0; i < int(marks_.size()); ++i) {
            if (start >= marks_[i].start && start < marks_[i].end) {
                select(i);
                break;
            }
        }
        changed();
    }

    int x(Time value) const
    {
        if (value < window_.start) return -12;
        if (value > window_.end) return width() + 12;
        return 6 + qRound(std::max(1, width() - 12) * double(value - window_.start) /
                          double(window_.end - window_.start));
    }

    Time time(int px) const
    {
        auto fraction = std::clamp(double(px - 6) / std::max(1, width() - 12), 0.0, 1.0);
        return window_.start + std::llround(fraction * double(window_.end - window_.start));
    }

    QRect rectangle(Range range) const
    {
        return QRect(x(range.start), 9, std::max(1, x(range.end) - x(range.start)), 20);
    }

    std::vector<Range>& marks_;
    std::vector<Range> colored_;
    const Time duration_;
    const QColor color_;
    Range window_{0, duration_};
    Time position_ = 0;
    Time origin_ = 0;
    int selected_ = -1;
    int pressedX_ = 0;
    int edge_ = 0;
    bool showMarks_ = true;
    std::optional<Range> dragging_;
};

class PreviewCanvas final : public QWidget {
public:
    PreviewCanvas(QSize sourceSize, QWidget* parent) : QWidget(parent), sourceSize_(sourceSize)
    {
        setMinimumSize(320, 180);
        setFocusPolicy(Qt::StrongFocus);
        setToolTip(UILanguage::text("Silent sampled preview. Space plays or pauses. Left and Right skip ten seconds."));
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

std::optional<Range> editRange(QWidget* parent, const QString& title, Range initial, Time duration, Time playhead)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto* layout = new QFormLayout(&dialog);
    auto timeInput = [&](const QString& label, Time value) {
        auto* row = new QHBoxLayout;
        auto* input = new QDoubleSpinBox(&dialog);
        input->setDecimals(6);
        input->setRange(0, double(duration) / second);
        input->setValue(double(value) / second);
        input->setSingleStep(0.01);
        input->setSuffix(UILanguage::text(" s"));
        row->addWidget(input, 1);
        auto* here = new QPushButton(UILanguage::text("Use playhead"), &dialog);
        row->addWidget(here);
        QObject::connect(here, &QPushButton::clicked, &dialog, [=] { input->setValue(double(playhead) / second); });
        layout->addRow(label, row);
        return input;
    };
    auto* start = timeInput(UILanguage::russian() ? UILanguage::text("Range start") : QStringLiteral("Start"), initial.start);
    auto* end = timeInput(UILanguage::russian() ? UILanguage::text("Range end") : QStringLiteral("End"), initial.end);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (end->value() <= start->value()) {
            QMessageBox::information(&dialog, title, UILanguage::text("End must be later than start."));
            return;
        }
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return {};
    return Range{std::llround(start->value() * second), std::llround(end->value() * second)};
}

bool autoScan(QWidget* parent,const QString& source,const AnalysisRegions& regions,Time duration,
              Time minimum,int delta,MotionMap::Review edits,std::vector<Range>& output,QString& error) {
    HardwareDecoder decoder;
    std::atomic<bool> cancel{false},done{false};std::atomic<int> percent{0};
    std::vector<Range> found;QString failure;
    QProgressDialog progress(UILanguage::text("Scanning motion in the analysis areas..."),UILanguage::text("Cancel"),0,100,parent);
    progress.setWindowModality(Qt::WindowModal);progress.setAutoClose(false);progress.setAutoReset(false);
    progress.setMinimumDuration(0);
    QObject::connect(&progress,&QProgressDialog::canceled,&progress,[&]{cancel=true;decoder.requestCancellation();});
    QEventLoop loop;QTimer poll;
    QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
        if(done.load()){loop.quit();return;}if(!cancel)progress.setValue(percent.load());
    });
    std::thread worker([&]{
        try {
            if(cancel || !decoder.openVideo(source.toUtf8().toStdString(),false,false))
                throw std::runtime_error("Cannot open source");
            qint64 span=0;
            if(!decoder.motionVideoSpan(span)||span!=duration)throw std::runtime_error("Source clock changed");
            edits.automatic=true;
            ASEScreen::Analysis detector(duration,edits.frameSize,regions,edits,minimum,delta);
            const bool ok=decoder.scanMotionFrames([&](const cv::Mat& image,qint64 t){
                if(cancel)return false;
                detector.observe(image,t);
                percent = int(100.0 * double(t) / double(duration));
                return !cancel;
            }, 960);
            if(!ok||cancel)throw std::runtime_error(decoder.getLastError());
            found=detector.finish();
        }catch(const std::exception& e){failure=QString::fromUtf8(e.what());}
        catch(...){failure=UILanguage::text("Unexpected scan error");}
        done=true;
    });
    progress.show();poll.start(100);loop.exec();poll.stop();worker.join();progress.hide();
    if(cancel){error=UILanguage::text("Cancelled; existing marks retained.");return false;}
    if(!failure.isEmpty()){error=failure;return false;}
    output=std::move(found);return true;
}
}

bool runMotionReview(QWidget* parent, const QString& source, const AnalysisRegions& regions,
                     const QString& suggestedMap, const QString& fallbackMap,
                     const QString& captureReport)
{
    HardwareDecoder probe;
    qint64 durationUs = 0;
    if (!QFileInfo(source).isFile() || !probe.openVideo(source.toUtf8().toStdString(), false, false) ||
        !probe.motionVideoSpan(durationUs) || durationUs <= 0) {
        QMessageBox::warning(parent, UILanguage::text("Motion Review"), UILanguage::text("Cannot establish the source video duration."));
        return false;
    }
    const Time duration = durationUs;
    const auto info = probe.getVideoInfo();
    const QSize frameSize(info.width, info.height);
    probe.close();

    AnalysisRegions mapped;
    try {
        mapped = regions.toFrameSize(frameSize);
    } catch (const std::exception& error) {
        QMessageBox::warning(parent, UILanguage::text("Motion Review"), UILanguage::message(QString::fromUtf8(error.what())));
        return false;
    }
    const auto sourceId = MotionMap::identity(source, duration);
    const auto roi = MotionMap::regionObject(mapped);
    MotionMap::Review review;
    review.frameSize = frameSize;

    QDialog dialog(parent);
    dialog.setWindowTitle(UILanguage::text("Video Editor — ") + QFileInfo(source).fileName());
    dialog.resize(970, 690);
    auto* layout = new QVBoxLayout(&dialog);
    auto* video = new PreviewCanvas(frameSize, &dialog);
    layout->addWidget(video, 1);
    auto button = [&](QHBoxLayout* row, const QString& text) {
        auto* result = new QPushButton(text, &dialog);
        result->setAutoDefault(false);
        row->addWidget(result);
        return result;
    };
    auto* controlPanel = new QWidget(&dialog);
    auto* playbackRow = new QHBoxLayout(controlPanel);
    playbackRow->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(controlPanel);
    auto* play = button(playbackRow, UILanguage::text("Play"));
    auto* back = button(playbackRow, UILanguage::text("−10 s"));
    auto* forward = button(playbackRow, UILanguage::text("+10 s"));
    auto* previous = button(playbackRow, UILanguage::text("Previous mark"));
    auto* next = button(playbackRow, UILanguage::text("Next mark"));
    playbackRow->addStretch();
    auto* timeLabel = new QLabel(&dialog);
    timeLabel->setToolTip(UILanguage::text("Playhead on the source timeline"));
    playbackRow->addWidget(timeLabel);
    auto* movingInstructions = new QLabel(UILanguage::text("Drag to mark a range. Drag its edges to adjust it."), &dialog);
    movingInstructions->setWordWrap(true);
    auto* zoomRow = new QHBoxLayout;
    layout->addLayout(zoomRow);
    zoomRow->addWidget(movingInstructions, 1);
    auto* visibleTimes = new QLabel(&dialog);
    zoomRow->addWidget(visibleTimes);
    zoomRow->addWidget(new QLabel(UILanguage::text("Zoom"), &dialog));
    auto* zoom = new QComboBox(&dialog);
    zoom->setAccessibleName(UILanguage::text("Zoom"));
    zoom->addItems({UILanguage::text("Entire video"), UILanguage::text("60 s"), UILanguage::text("10 s"), UILanguage::text("1 s")});
    zoomRow->addWidget(zoom);
    auto* pan = new QScrollBar(Qt::Horizontal, &dialog);
    pan->setAccessibleName(UILanguage::text("Visible time range"));
    layout->addWidget(pan);
    pan->hide();

    auto* tracks = new QWidget(&dialog);
    auto* trackLayout = new QVBoxLayout(tracks);
    trackLayout->setContentsMargins(0, 0, 0, 0);
    trackLayout->setSpacing(4);
    layout->addWidget(tracks);
    auto* cutHeader = new QHBoxLayout;
    trackLayout->addLayout(cutHeader);
    cutHeader->addWidget(new QLabel(UILanguage::text("<b>Final video</b>"), &dialog));
    auto* cutStatus = new QLabel(&dialog);
    cutHeader->addWidget(cutStatus, 1);
    auto* cutMode = new QComboBox(&dialog);
    cutMode->addItems({UILanguage::text("Exclude marked ranges"), UILanguage::text("Keep only marked ranges")});
    cutMode->setAccessibleName(UILanguage::text("Final video selection"));
    cutHeader->addWidget(cutMode);
    auto* cutActions = button(cutHeader, UILanguage::text("Ranges"));
    cutActions->setAccessibleName(UILanguage::text("Final video range actions"));
    auto* importMarks = button(cutHeader, UILanguage::text("Import…"));
    auto* saveMarks = button(cutHeader, UILanguage::text("Save…"));
    auto* resetMarks = button(cutHeader, UILanguage::text("Reset"));
    importMarks->setToolTip(UILanguage::text("Paste times or open a file to choose the parts to keep or cut."));
    saveMarks->setToolTip(UILanguage::text("Save final video marks to a separate file."));
    auto* cutTrack = new Timeline(review.output, duration, QColor("#369268"), &dialog);
    cutTrack->setAccessibleName(UILanguage::text("Final video timeline"));
    trackLayout->addWidget(cutTrack);

    auto* motionHeader = new QHBoxLayout;
    trackLayout->addLayout(motionHeader);
    motionHeader->addWidget(new QLabel(UILanguage::text("<b>Original motion</b>"), &dialog));
    auto* motionStatus = new QLabel(&dialog);
    motionHeader->addWidget(motionStatus, 1);
    auto* motionMode = new QComboBox(&dialog);
    motionMode->addItems({UILanguage::text("Automatic"), UILanguage::text("Use marked ranges")});
    motionMode->setAccessibleName(UILanguage::text("Original motion selection"));
    motionMode->setToolTip(UILanguage::text("Marked ranges retain the original motion. Elsewhere, only detected screen changes are shown."));
    motionHeader->addWidget(motionMode);
    auto* scan = button(motionHeader, UILanguage::text("Find motion"));
    auto* motionActions = button(motionHeader, UILanguage::text("Ranges"));
    motionActions->setAccessibleName(UILanguage::text("Original motion range actions"));
    auto* motionTrack = new Timeline(review.motion, duration, QColor("#3e7ec9"), &dialog);
    motionTrack->setAccessibleName(UILanguage::text("Original motion timeline"));
    trackLayout->addWidget(motionTrack);

    auto* freezePanel = new QWidget(&dialog);
    auto* freezeRow = new QHBoxLayout(freezePanel);
    freezeRow->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(freezePanel);
    auto* freezeEnabled = new QCheckBox(UILanguage::text("Freeze selected areas"), &dialog);
    freezeEnabled->setToolTip(UILanguage::text("Hold the selected part of the picture from the start of its interval. Audio keeps playing."));
    freezeRow->addWidget(freezeEnabled);
    auto* freezeList = new QComboBox(&dialog);
    freezeList->setAccessibleName(UILanguage::text("Frozen area time intervals"));
    freezeRow->addWidget(freezeList, 1);
    auto* freezeAdd = button(freezeRow, UILanguage::text("Add area…"));
    auto* freezeActions = button(freezeRow, UILanguage::text("Area actions"));

    auto* drawingPanel = new QWidget(&dialog);
    auto* drawingRow = new QHBoxLayout(drawingPanel);
    drawingRow->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(drawingPanel);
    drawingRow->addWidget(new QLabel(UILanguage::text("Check the suggested area or draw a rectangle."), &dialog), 1);
    auto* finishDrawing = button(drawingRow, UILanguage::text("Use this area"));
    auto* cancelDrawing = button(drawingRow, UILanguage::text("Cancel selection"));
    drawingPanel->hide();

    auto* footer = new QHBoxLayout;
    layout->addLayout(footer);
    auto* advanced = button(footer, UILanguage::text("More options"));
    auto* status = new QLabel(&dialog);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status->setWordWrap(true);
    footer->addWidget(status, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto* apply = buttons->addButton(UILanguage::text("Apply to this video"), QDialogButtonBox::AcceptRole);
    footer->addWidget(buttons);
    apply->setToolTip(UILanguage::text("Save the final video ranges, motion mode and frozen areas for this source."));

    Time position = 0;
    Timeline* activeTrack = cutTrack;
    QTimer playback;
    playback.setInterval(200);
    auto stopPlayback = [&] {
        playback.stop();
        play->setText(UILanguage::text("Play"));
    };
    struct Drawing {
        Range range;
        int replace;
    };
    std::optional<Drawing> drawing;
    Preview preview(source, frameSize, [&](QImage image, const std::vector<MotionMap::Freeze>& visible) {
        video->present(image, visible);
    });

    Time span = duration, firstVisible = 0;
    auto showWindow = [&](Time start) {
        firstVisible = std::clamp<Time>(start, 0, duration - span);
        const Time last = firstVisible + span;
        cutTrack->setWindow(firstVisible, last);
        motionTrack->setWindow(firstVisible, last);
        visibleTimes->setText(span == duration ? QString() : rangeLabel({firstVisible, last}));
        const QSignalBlocker block(pan);
        pan->setVisible(span < duration);
        if (span < duration) {
            // Map the whole source into the scrollbar even for multi-hour recordings.
            pan->setRange(0, 10000000);
            auto page = qRound(10000000.0 * double(span) / double(duration));
            pan->setPageStep(std::max(1, page));
            pan->setSingleStep(std::max(1, page / 10));
            pan->setValue(qRound(10000000.0 * double(firstVisible) / double(duration - span)));
        }
    };
    QObject::connect(zoom, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        const Time spans[] = {duration, 60 * second, 10 * second, second};
        if (index < 0 || index >= 4) return;
        span = std::min(duration, spans[index]);
        showWindow(position - span / 2);
    });
    QObject::connect(pan, &QScrollBar::valueChanged, &dialog, [&](int value) {
        stopPlayback();
        showWindow(std::llround(double(value) * double(duration - span) / 10000000.0));
    });
    auto seek = [&](Time time) {
        position = std::clamp<Time>(time, 0, duration);
        if (position < firstVisible || position > firstVisible + span) showWindow(position - span / 2);
        timeLabel->setText(stamp(position) + " / " + stamp(duration));
        cutTrack->position(position);
        motionTrack->position(position);
        std::vector<MotionMap::Freeze> visible;
        if (review.freezeEnabled && !drawing) {
            for (const auto& freeze : review.freezes)
                if (position >= freeze.range.start && position < freeze.range.end) visible.push_back(freeze);
        }
        preview.seek(std::min(position, duration - 1), std::move(visible));
    };
    // Only display the analysis of this source and these masks. The report
    // remains read-only. Switching modes never silently rewrites manual marks.
    std::optional<std::vector<Range>> automaticRanges;
    QJsonArray analysisMasks;
    if (!captureReport.isEmpty()) {
        QFile file(captureReport);
        if (file.open(QIODevice::ReadOnly)) {
            const auto data=QJsonDocument::fromJson(file.readAll()).object();
            if (data.value("version").toInt()==1 && data.value("origin").toString()=="automatic"
                && data.value("source").toObject()==sourceId && data.value("analysisRegions").toObject()==roi
                && data.value("freezeMasks").isArray()) {
                try {
                    analysisMasks=data.value("freezeMasks").toArray();
                    automaticRanges=MotionMap::Detail::decodeRanges(data.value("intervals"),duration);
                } catch (const std::exception&) { /* Ignore invalid optional reports. */ }
            }
        }
    }
    auto refresh = [&] {
        const auto kept = MotionMap::keptRanges(review, duration);
        cutTrack->display(kept);
        const bool current=automaticRanges && analysisMasks==MotionMap::activeMasks(review);
        if (review.automatic) motionTrack->display(current ? *automaticRanges : std::vector<Range>{},false);
        else motionTrack->display(review.motion);
        if (kept.empty()) cutStatus->setText(UILanguage::text("No video selected"));
        else if (kept.size() == 1 && kept.front() == Range{0, duration}) cutStatus->setText(UILanguage::text("Whole video"));
        else cutStatus->setText(UILanguage::text("%1 kept · AAC audio").arg(qulonglong(kept.size())));
        if (review.automatic) motionStatus->setText(current
            ? UILanguage::text("%1 detected at last export").arg(qulonglong(automaticRanges->size()))
            : UILanguage::text("Detect during export"));
        else if (review.motion.empty()) motionStatus->setText(UILanguage::text("Changes only"));
        else motionStatus->setText(UILanguage::text("%1 marked").arg(qulonglong(review.motion.size())));
        cutStatus->setToolTip(UILanguage::text("Green ranges appear in the final video, in source order, with their audio."));
        motionStatus->setToolTip(UILanguage::text("Blue ranges keep the original moving image when they intersect the kept video."));
        saveMarks->setEnabled(!review.output.empty() && !kept.empty());
        resetMarks->setEnabled(!review.output.empty() || review.cutMode == MotionMap::CutMode::KeepOnly);
        apply->setEnabled(!kept.empty() && !drawing);
    };
    auto refreshFreezes = [&](int selected) {
        const QSignalBlocker block(freezeEnabled);
        freezeEnabled->setChecked(review.freezeEnabled);
        freezeList->clear();
        for (const auto& freeze : review.freezes) freezeList->addItem(rangeLabel(freeze.range));
        if (review.freezes.empty()) freezeList->addItem(UILanguage::text("No frozen areas"));
        else freezeList->setCurrentIndex(std::clamp(selected, 0, int(review.freezes.size()) - 1));
        freezeList->setEnabled(!review.freezes.empty());
        freezeActions->setEnabled(!review.freezes.empty());
        refresh();
    };
    auto refreshModes = [&] {
        const QSignalBlocker cutBlock(cutMode);
        const QSignalBlocker motionBlock(motionMode);
        cutMode->setCurrentIndex(review.cutMode == MotionMap::CutMode::KeepOnly ? 1 : 0);
        motionMode->setCurrentIndex(review.automatic ? 0 : 1);
        refresh();
    };
    const auto marksDir = QFileInfo(captureReport.isEmpty() ? source : captureReport).absolutePath();
    auto replaceCuts = [&](std::vector<Range> marks, bool keep) {
        activeTrack = cutTrack;
        review.output = std::move(marks);
        review.cutMode = keep ? MotionMap::CutMode::KeepOnly : MotionMap::CutMode::Exclude;
        cutTrack->select(-1);
        refreshModes();
    };
    QObject::connect(importMarks, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        if (auto result = EditMarks::importDialog(&dialog, marksDir, duration)) {
            replaceCuts(std::move(result->marks), result->keep);
            seek(review.output.front().start);
        }
    });
    QObject::connect(saveMarks, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        EditMarks::saveDialog(&dialog, marksDir, source, review.output,
                              review.cutMode == MotionMap::CutMode::KeepOnly, duration);
    });
    QObject::connect(resetMarks, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        replaceCuts({}, false);
    });
    cutTrack->seek = seek;
    motionTrack->seek = seek;
    cutTrack->activated = [&] { activeTrack = cutTrack; };
    motionTrack->activated = [&] { activeTrack = motionTrack; };
    cutTrack->changed = refresh;
    motionTrack->changed = [&] {
        review.automatic = false;
        refreshModes();
    };
    QObject::connect(cutMode, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        review.cutMode = index == 0 ? MotionMap::CutMode::Exclude : MotionMap::CutMode::KeepOnly;
        activeTrack = cutTrack;
        refresh();
    });
    QObject::connect(motionMode, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        review.automatic = index == 0;
        activeTrack = motionTrack;
        refresh();
    });

    QObject::connect(&playback, &QTimer::timeout, &dialog, [&] {
        if (preview.busy()) return;
        seek(std::min(position + 200000, duration));
        if (position == duration) stopPlayback();
    });
    auto togglePlayback = [&] {
        if (drawing) return;
        if (playback.isActive()) { stopPlayback(); return; }
        if (position == duration) seek(0);
        playback.start();
        play->setText(UILanguage::text("Pause"));
    };
    auto step = [&](Time distance) {
        if (!drawing) seek(std::clamp(position + distance, Time(0), Time(duration)));
    };
    QObject::connect(play, &QPushButton::clicked, &dialog, togglePlayback);
    QObject::connect(back, &QPushButton::clicked, &dialog, [&] { step(-10 * second); });
    QObject::connect(forward, &QPushButton::clicked, &dialog, [&] { step(10 * second); });
    QObject::connect(previous, &QPushButton::clicked, &dialog, [&] { activeTrack->jump(false); });
    QObject::connect(next, &QPushButton::clicked, &dialog, [&] { activeTrack->jump(true); });
    auto shortcut = [&](int key, const std::function<void()>& action) {
        auto* result = new QShortcut(QKeySequence(key), video);
        result->setContext(Qt::WidgetShortcut);
        QObject::connect(result, &QShortcut::activated, &dialog, action);
    };
    shortcut(Qt::Key_Left, [&] { step(-10 * second); });
    shortcut(Qt::Key_Right, [&] { step(10 * second); });
    shortcut(Qt::Key_Space, togglePlayback);

    auto initialRange = [&] {
        const Time start = std::min(position, duration - 1);
        return Range{start, std::min(duration, start + 10 * second)};
    };
    auto configureRanges = [&](QPushButton* control, Timeline* timeline, const std::vector<Range>& ranges) {
        auto* menu = new QMenu(control);
        auto* add = menu->addAction(UILanguage::text("Add by time…"));
        auto* edit = menu->addAction(UILanguage::text("Edit selected bounds…"));
        auto* remove = menu->addAction(UILanguage::text("Remove selected range"));
        auto* clear = menu->addAction(UILanguage::text("Clear ranges"));
        clear->setVisible(timeline != cutTrack);
        control->setMenu(menu);
        const auto* rangeList = &ranges;
        QObject::connect(menu, &QMenu::aboutToShow, &dialog, [&, timeline, edit, remove, clear, rangeList] {
            activeTrack = timeline;
            edit->setEnabled(timeline->selectedRange().has_value());
            remove->setEnabled(timeline->selectedRange().has_value());
            clear->setEnabled(!rangeList->empty());
        });
        QObject::connect(add, &QAction::triggered, &dialog, [&, timeline] {
            stopPlayback();
            if (const auto range = editRange(&dialog, UILanguage::text("Add range"), initialRange(), duration, position))
                timeline->store(*range);
        });
        QObject::connect(edit, &QAction::triggered, &dialog, [&, timeline] {
            stopPlayback();
            if (const auto initial = timeline->selectedRange()) {
                const auto range = editRange(&dialog, UILanguage::text("Edit range bounds"), *initial, duration, position);
                if (range) timeline->store(*range, timeline->selected());
            }
        });
        QObject::connect(remove, &QAction::triggered, &dialog, [timeline] { timeline->remove(); });
        QObject::connect(clear, &QAction::triggered, &dialog, [&, timeline] {
            if (QMessageBox::question(&dialog, UILanguage::text("Clear ranges"), UILanguage::text("Remove all ranges on this timeline?")) == QMessageBox::Yes)
                timeline->clear();
        });
    };
    configureRanges(cutActions, cutTrack, review.output);
    configureRanges(motionActions, motionTrack, review.motion);

    auto setDrawing = [&](bool active) {
        controlPanel->setEnabled(!active);
        tracks->setEnabled(!active);
        zoom->setEnabled(!active);
        pan->setEnabled(!active);
        freezePanel->setVisible(!active);
        advanced->setEnabled(!active);
        drawingPanel->setVisible(active);
        finishDrawing->setEnabled(false);
        video->drawArea(active);
        refresh();
    };
    video->selectionChanged = [&] { finishDrawing->setEnabled(video->selection().isValid()); };
    auto beginDrawing = [&](Range range, int replace) {
        drawing = Drawing{range, replace};
        setDrawing(true);
        seek(range.start);
    };
    auto leaveDrawing = [&] {
        drawing.reset();
        setDrawing(false);
        refreshFreezes(freezeList->currentIndex());
        seek(position);
    };
    QObject::connect(freezeEnabled, &QCheckBox::toggled, &dialog, [&](bool enabled) {
        review.freezeEnabled = enabled;
        refresh();
        seek(position);
    });
    QObject::connect(freezeList, &QComboBox::activated, &dialog, [&](int index) {
        if (index >= 0 && index < int(review.freezes.size())) {
            stopPlayback();
            seek(review.freezes[index].range.start);
        }
    });
    QObject::connect(freezeAdd, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        const auto initial = activeTrack->selectedRange().value_or(initialRange());
        if (const auto range = editRange(&dialog, UILanguage::text("Freeze area interval"), initial, duration, position))
            beginDrawing(*range, -1);
    });
    QObject::connect(finishDrawing, &QPushButton::clicked, &dialog, [&] {
        const auto rect = video->selection();
        if (!drawing || !rect.isValid()) return;
        int selected = drawing->replace;
        const MotionMap::Freeze freeze{drawing->range, rect};
        if (selected < 0) {
            selected = int(review.freezes.size());
            review.freezes.push_back(freeze);
        } else {
            review.freezes[selected] = freeze;
        }
        review.freezeEnabled = true;
        leaveDrawing();
        refreshFreezes(selected);
    });
    QObject::connect(cancelDrawing, &QPushButton::clicked, &dialog, leaveDrawing);
    auto* freezeMenu = new QMenu(freezeActions);
    freezeActions->setMenu(freezeMenu);
    auto* editFreeze = freezeMenu->addAction(UILanguage::text("Edit interval…"));
    auto* redrawFreeze = freezeMenu->addAction(UILanguage::text("Redraw area"));
    auto* removeFreeze = freezeMenu->addAction(UILanguage::text("Remove area"));
    QObject::connect(editFreeze, &QAction::triggered, &dialog, [&] {
        const int index = freezeList->currentIndex();
        if (index < 0 || index >= int(review.freezes.size())) return;
        stopPlayback();
        auto& freeze = review.freezes[index];
        if (const auto range = editRange(&dialog, UILanguage::text("Freeze area interval"), freeze.range, duration, position)) {
            freeze.range = *range;
            refreshFreezes(index);
            seek(range->start);
        }
    });
    QObject::connect(redrawFreeze, &QAction::triggered, &dialog, [&] {
        const int index = freezeList->currentIndex();
        if (index < 0 || index >= int(review.freezes.size())) return;
        stopPlayback();
        beginDrawing(review.freezes[index].range, index);
    });
    QObject::connect(removeFreeze, &QAction::triggered, &dialog, [&] {
        const int index = freezeList->currentIndex();
        if (index < 0 || index >= int(review.freezes.size())) return;
        review.freezes.erase(review.freezes.begin() + index);
        refreshFreezes(index);
        seek(position);
    });

    double minimumStill = 0.65;
    int motionTolerance = 16;
    auto* options = new QMenu(advanced);
    advanced->setMenu(options);
    auto* detectionOptions = options->addAction(UILanguage::text("Motion detection settings…"));
    auto* importMotion = options->addAction(UILanguage::text("Import motion ranges…"));
    auto* exportMotion = options->addAction(UILanguage::text("Export motion ranges…"));
    QObject::connect(detectionOptions, &QAction::triggered, &dialog, [&] {
        stopPlayback();
        QDialog optionsDialog(&dialog);
        optionsDialog.setWindowTitle(UILanguage::text("Motion detection settings"));
        auto* form = new QFormLayout(&optionsDialog);
        auto* minimum = new QDoubleSpinBox(&optionsDialog);
        minimum->setRange(0.1, 5);
        minimum->setValue(minimumStill);
        minimum->setSuffix(UILanguage::text(" s"));
        form->addRow(UILanguage::text("Minimum duration of continuous video"), minimum);
        auto* tolerance = new QSpinBox(&optionsDialog);
        tolerance->setRange(1, 63);
        tolerance->setValue(motionTolerance);
        form->addRow(UILanguage::text("Motion tolerance"), tolerance);
        auto* ok = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &optionsDialog);
        form->addRow(ok);
        QObject::connect(ok, &QDialogButtonBox::accepted, &optionsDialog, &QDialog::accept);
        QObject::connect(ok, &QDialogButtonBox::rejected, &optionsDialog, &QDialog::reject);
        if (optionsDialog.exec() == QDialog::Accepted) {
            minimumStill = minimum->value();
            motionTolerance = tolerance->value();
        }
    });
    QObject::connect(importMotion, &QAction::triggered, &dialog, [&] {
        stopPlayback();
        const auto name = QFileDialog::getOpenFileName(&dialog, UILanguage::text("Import motion ranges"), suggestedMap,
                                                      UILanguage::text("Saved motion ranges (*.json)"));
        if (name.isEmpty()) return;
        try {
            QJsonObject oldRoi;
            auto ranges = MotionMap::load(name, sourceId, &oldRoi, false);
            if (oldRoi != roi && QMessageBox::question(&dialog, UILanguage::text("Changed analysis areas"),
                    UILanguage::text("Load the motion ranges for review with the current analysis areas?")) != QMessageBox::Yes)
                return;
            review.motion = std::move(ranges);
            review.automatic = false;
            motionTrack->select(-1);
            activeTrack = motionTrack;
            refreshModes();
            status->setText(UILanguage::text("Motion ranges imported."));
        } catch (const std::exception& error) {
            QMessageBox::warning(&dialog, UILanguage::text("Import motion ranges"), UILanguage::message(QString::fromUtf8(error.what())));
        }
    });
    QObject::connect(exportMotion, &QAction::triggered, &dialog, [&] {
        stopPlayback();
        if (review.automatic) {
            QMessageBox::information(&dialog, UILanguage::text("Export motion ranges"),
                UILanguage::text("Switch Original motion to Use marked ranges to export a manual motion map."));
            return;
        }
        const auto path = QFileDialog::getSaveFileName(&dialog, UILanguage::text("Export motion ranges"), suggestedMap,
                                                       UILanguage::text("Saved motion ranges (*.json)"));
        if (path.isEmpty()) return;
        const QString base = QFileInfo(path).fileName();
        if (base != "motion-intervals.json" && !base.endsWith(".motion-intervals.json")) {
            QMessageBox::warning(&dialog, UILanguage::text("Export motion ranges"),
                                 UILanguage::text("Use motion-intervals.json or a name ending in .motion-intervals.json."));
            return;
        }
        if (MotionMap::identity(source, duration) != sourceId || !MotionMap::save(path, sourceId, roi, review.motion))
            QMessageBox::warning(&dialog, UILanguage::text("Export motion ranges"), UILanguage::text("Cannot export the motion ranges. Check the source and destination."));
    });
    QObject::connect(scan, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        if (!review.motion.empty() && QMessageBox::question(&dialog, UILanguage::text("Find motion"),
                UILanguage::text("Replace the marked motion ranges with new suggestions?")) != QMessageBox::Yes)
            return;
        QString error;
        std::vector<Range> found;
        if (!autoScan(&dialog, source, mapped, duration, std::llround(minimumStill * second), motionTolerance, review, found, error)) {
            status->setText(UILanguage::message(error));
            return;
        }
        review.motion = std::move(found);
        review.automatic = false;
        activeTrack = motionTrack;
        motionTrack->select(-1);
        refreshModes();
        status->setText(UILanguage::text("Inspect the suggested ranges before applying."));
    });

    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(apply, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        if (drawing || MotionMap::keptRanges(review, duration).empty()) return;
        if (MotionMap::identity(source, duration) != sourceId) {
            QMessageBox::warning(&dialog, UILanguage::text("Motion Review"), UILanguage::text("The source changed. Reopen Motion Review before applying."));
            return;
        }
        if (!MotionMap::saveReview(suggestedMap, sourceId, roi, review)) {
            QMessageBox::warning(&dialog, UILanguage::text("Motion Review"), UILanguage::text("Cannot save the review for this video."));
            return;
        }
        dialog.accept();
    });

    const auto exists = [](const QString& name) {
        return !name.isEmpty() && (QFileInfo::exists(MotionMap::reviewPath(name)) || QFileInfo::exists(name));
    };
    const bool hasSourceReview = QFileInfo::exists(MotionMap::reviewPath(suggestedMap));
    const auto saved = hasSourceReview || !exists(fallbackMap) ? suggestedMap : fallbackMap;
    if (exists(saved)) {
        try {
            QJsonObject oldRoi;
            auto stored = MotionMap::loadReview(saved, sourceId, &oldRoi, false);
            if (!stored.frameSize.isEmpty() && stored.frameSize != frameSize)
                throw std::runtime_error("Saved review dimensions differ from the source");
            if (oldRoi != roi) {
                status->setText(UILanguage::text("Analysis areas changed. Review the motion ranges before applying."));
                QMessageBox::information(&dialog, UILanguage::text("Changed analysis areas"), status->text());
            }
            stored.frameSize = frameSize;
            review = std::move(stored);
        } catch (const std::exception& error) {
            status->setText(UILanguage::text("Saved review unavailable. Applying will replace it."));
            QMessageBox::warning(&dialog, UILanguage::text("Motion Review"), UILanguage::message(QString::fromUtf8(error.what())));
        }
    }

    refreshModes();
    refreshFreezes(0);
    seek(0);
    video->setFocus();
    const bool accepted = dialog.exec() == QDialog::Accepted;
    stopPlayback();
    return accepted;
}
