#include "uilanguage.h"
#include "motionreview.h"
#include "editmarksdialog.h"
#include <QScrollBar>
#include <QSlider>
#include "motionmap.h"
#include "hardwaredecoder.h"
#include "screenanalysis.h"
#include "cornerpreview.h"
#include <QCoreApplication>
#include <QImage>
#include <QIcon>
#include <QPixmap>
#include <cmath>

#include <QAction>
#include <QApplication>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QVideoSink>
#include <QVideoFrame>
#include <QUrl>
#include <QKeyEvent>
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
#include <QWheelEvent>
#include <QPainter>
#include <QPolygon>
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

// Tab is normally consumed by Qt focus traversal. Here it navigates markers,
// as in the reference editor; leave nested dialogs and text fields untouched.
class MarkerNavigation final : public QObject {
public:
    MarkerNavigation(QDialog* dialog,std::function<void()> previous,std::function<void()> next,std::function<void()> play)
        : QObject(dialog),dialog_(dialog),prev_(std::move(previous)),next_(std::move(next)),play_(std::move(play)) {
        qApp->installEventFilter(this);
    }
    ~MarkerNavigation() override { qApp->removeEventFilter(this); }
protected:
    bool eventFilter(QObject* object,QEvent* event) override {
        if(event->type()!=QEvent::KeyPress || QApplication::activeModalWidget()!=dialog_)return false;
        auto* widget=qobject_cast<QWidget*>(object);
        if(!widget || widget->window()!=dialog_)return false;
        auto* key=static_cast<QKeyEvent*>(event);
        if(key->key()==Qt::Key_Space && key->modifiers()==Qt::NoModifier){if(!key->isAutoRepeat())play_();return true;}
        if(key->key()==Qt::Key_Backtab || (key->key()==Qt::Key_Tab && key->modifiers()==Qt::ShiftModifier)){prev_();return true;}
        if(key->key()==Qt::Key_Tab && key->modifiers()==Qt::NoModifier){next_();return true;}
        return false;
    }
private:
    QDialog* dialog_;
    std::function<void()> prev_,next_,play_;
};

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
    std::function<void()> selectionChanged;
    std::function<void()> beforeEdit;
    std::function<void(bool)> setKept;
    std::function<void(Time,double,int)> zoomAt;
    std::vector<Time>* points = nullptr; // final video only
    std::optional<Range> chosen;
    std::optional<Time> picked;
    std::vector<Time> boundaries() const { return EditSegments::points(points ? *points : std::vector<Time>{}, marks_, duration_); }
    void choose(Time at, bool before = false) {
        chosen = EditSegments::fragment(boundaries(), at, before);
        update(); if (selectionChanged) selectionChanged();
    }
    void clearChoice() { chosen.reset(); picked.reset(); update(); if(selectionChanged)selectionChanged(); }
    void selectAtPixel(int px) {
        const auto t=time(px);picked.reset();
        int best=7;
        for(auto b:boundaries()) {const int d=std::abs(px-x(b));if(d<best){best=d;picked=b;}}
        choose(picked.value_or(t),picked.has_value());seek(picked.value_or(t));
    }
    void addPoint(Time at) {
        if (!points) return;
        if(at>0 && at<duration_ && std::find(points->begin(),points->end(),at)==points->end()) {
            if(beforeEdit)beforeEdit();
            EditSegments::add(*points,at,duration_);
        }
        picked=at; choose(at,true); changed();
    }
    void erasePoint() {
        if(!points || !picked || *picked<=0 || *picked>=duration_) return;
        auto b=boundaries(); auto it=std::find(b.begin(),b.end(),*picked);
        if(it==b.end() || it==b.begin() || std::next(it)==b.end())return;
        if(beforeEdit)beforeEdit();
        const Range merged{*std::prev(it),*std::next(it)};
        // Merge with the preceding fragment's state; undo restores both states.
        const bool marked=std::any_of(marks_.begin(),marks_.end(),[&](Range r){return merged.start>=r.start && merged.start<r.end;});
        marks_=EditSegments::set(std::move(marks_),merged,marked,duration_);
        points->erase(std::remove(points->begin(),points->end(),*picked),points->end());
        picked.reset(); chosen=merged; changed(); update();
    }
    void setFragment(bool marked) {
        if(!chosen || !points)return;
        if(beforeEdit)beforeEdit();
        // Keep both boundaries even if two adjacent fragments acquire the same state.
        EditSegments::add(*points,chosen->start,duration_);
        EditSegments::add(*points,chosen->end,duration_);
        marks_=EditSegments::set(std::move(marks_),*chosen,marked,duration_);
        changed(); update();
    }

    int selected() const { return selected_; }
    void setWindow(Time first, Time last) { window_ = {first, last}; if(points)setMinimumHeight(57); update(); }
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
        if (points) {
            auto b=boundaries();
            if(forward) {
                auto i=std::upper_bound(b.begin(),b.end(),position_);
                if(i==b.end())return;
                picked=*i; choose(*i,true); seek(*i);
            } else {
                auto i=std::lower_bound(b.begin(),b.end(),position_);
                if(i==b.begin())return;
                --i; picked=*i; choose(*i,false); seek(*i);
            }
            return;
        }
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
        paint.fillRect(6, 9, std::max(1, width() - 12), 20, points ? QColor("#9e4145") : palette().mid().color());
        for (auto range : colored_)
            paint.fillRect(rectangle(range), color_);
        if (points) {
            for(auto t:boundaries()) {
                const bool selected=picked && *picked==t;
                paint.setPen(QPen(selected ? QColor("#ffcf72") : QColor("#eeeeee"),selected?3:2));
                paint.drawLine(x(t),5,x(t),32);
                paint.setBrush(selected ? QColor("#ffcf72") : QColor("#eeeeee"));
                paint.drawPolygon(QPolygon({QPoint(x(t)-4,3),QPoint(x(t)+4,3),QPoint(x(t),9)}));
            }
            if(chosen) {
                paint.setPen(QPen(QColor("#ffc46b"),2));
                paint.setBrush(Qt::NoBrush);
                paint.drawRect(rectangle(*chosen).adjusted(0,-2,0,2));
            }
        } else if (showMarks_) {
            for (int i = 0; i < int(marks_.size()); ++i) {
                const auto range = (dragging_ && edge_ && i == selected_) ? *dragging_ : marks_[i];
                paint.setPen(QPen(i == selected_ ? QColor("#ffc46b") : palette().text().color(), 2));
                paint.drawLine(x(range.start), 7, x(range.start), 31);
                paint.drawLine(x(range.end), 7, x(range.end), 31);
                if (i == selected_) paint.drawRect(rectangle(range).adjusted(0, -2, 0, 2));
            }
        }
        if (dragging_) {
            paint.setBrush(Qt::NoBrush);
            paint.fillRect(rectangle(*dragging_), QColor(255, 195, 106, 95));
            paint.setPen(QPen(QColor("#ffc46b"), 2));
            paint.drawRect(rectangle(*dragging_).adjusted(0, -2, 0, 2));
        }
        const int cursor = x(position_);
        paint.setPen(QPen(QColor("#151515"), 4));
        paint.drawLine(cursor, 3, cursor, 35);
        paint.setPen(QPen(Qt::white, 2));
        paint.drawLine(cursor, 3, cursor, 35);
        if(points) {
            paint.setPen(palette().text().color());
            const int count=std::max(2,width()/170);
            for(int i=0;i<=count;++i) {
                const Time t=window_.start + (window_.end-window_.start)*i/count;
                const int px=x(t);paint.drawLine(px,36,px,41);
                const auto label=stamp(t);const int len=paint.fontMetrics().horizontalAdvance(label);
                paint.drawText(std::clamp(px-len/2,0,std::max(0,width()-len)),54,label);
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        if (activated) activated();
        pressedX_ = qRound(event->position().x());
        origin_ = time(pressedX_);
        if(points) {
            picked.reset();
            int best=7;
            for(auto t:boundaries()) {
                const int d=std::abs(pressedX_-x(t));
                if(d<best){best=d;picked=t;}
            }
            choose(picked.value_or(origin_),picked.has_value());
            return;
        }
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
        if(points && picked && *picked>0 && *picked<duration_) {
            auto b=boundaries(); auto i=std::find(b.begin(),b.end(),*picked);
            if(i!=b.end() && i!=b.begin() && std::next(i)!=b.end()) {
                const auto t=std::clamp(target,*std::prev(i)+1,*std::next(i)-1);
                range={std::min(t,*picked),std::max(t,*picked)};
            }
        } else if (edge_ && selected_ >= 0) {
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
        if(points) {
            if(dragging_ && dragging_->end>dragging_->start) {
                if(beforeEdit)beforeEdit();
                if(picked && *picked>0 && *picked<duration_) {
                    auto b=boundaries();auto i=std::find(b.begin(),b.end(),*picked);
                    if(i!=b.end() && i!=b.begin() && std::next(i)!=b.end()) {
                        const Time old=*picked;
                        const Time t=std::clamp(time(qRound(event->position().x())),*std::prev(i)+1,*std::next(i)-1);
                        for(auto& r:marks_) {if(r.start==old)r.start=t;if(r.end==old)r.end=t;}
                        points->erase(std::remove(points->begin(),points->end(),old),points->end());
                        EditSegments::add(*points,t,duration_); picked=t;choose(t,true);seek(t);
                    }
                } else {
                    chosen=*dragging_;picked.reset();
                    EditSegments::add(*points,chosen->start,duration_);
                    EditSegments::add(*points,chosen->end,duration_);
                    seek(chosen->start);
                }
                changed();
            } else seek(picked.value_or(origin_));
            dragging_.reset();update();return;
        }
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

    void wheelEvent(QWheelEvent* event) override {
        const int delta=event->angleDelta().y();
        if(!zoomAt || !delta){QWidget::wheelEvent(event);return;}
        const auto px=qRound(event->position().x());
        const double fraction=std::clamp(double(px-6)/std::max(1,width()-12),0.0,1.0);
        const int steps=std::max(1,std::abs(delta)/120)*(delta>0?1:-1);
        zoomAt(time(px),fraction,steps);
        event->accept();
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if(!points || event->button()!=Qt::LeftButton || !setKept)return;
        choose(time(qRound(event->position().x())));
        const bool isKept=std::any_of(colored_.begin(),colored_.end(),[&](Range r){return chosen->start>=r.start && chosen->end<=r.end;});
        setKept(!isKept);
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
    const auto keyframes=probe.indexedKeyframeTimes();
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
    auto* back = button(playbackRow, QStringLiteral("◀"));
    auto* forward = button(playbackRow, QStringLiteral("▶"));
    back->setToolTip(UILanguage::text("Previous keyframe (Left)"));
    forward->setToolTip(UILanguage::text("Next keyframe (Right)"));
    auto* previous = button(playbackRow, UILanguage::text("Previous mark"));
    auto* next = button(playbackRow, UILanguage::text("Next mark"));
    previous->setToolTip(UILanguage::text("Previous marker (Shift+Tab)"));
    next->setToolTip(UILanguage::text("Next marker (Tab)"));
    playbackRow->addStretch();
    auto* timeLabel = new QLabel(&dialog);
    timeLabel->setObjectName("sourcePlayhead");
    timeLabel->setToolTip(UILanguage::text("Playhead on the source timeline"));
    playbackRow->addWidget(timeLabel);
    auto* movingInstructions = new QLabel(UILanguage::text("M sets a marker. Double-click a fragment to cut or restore it."), &dialog);
    movingInstructions->setWordWrap(true);
    auto* zoomRow = new QHBoxLayout;
    layout->addLayout(zoomRow);
    zoomRow->addWidget(movingInstructions, 1);
    auto* visibleTimes = new QLabel(&dialog);
    zoomRow->addWidget(visibleTimes);
    zoomRow->addWidget(new QLabel(UILanguage::text("Zoom"), &dialog));
    auto* zoomOut=button(zoomRow,QStringLiteral("−"));
    auto* zoom = new QSlider(Qt::Horizontal,&dialog);
    zoom->setAccessibleName(UILanguage::text("Zoom"));
    zoom->setToolTip(UILanguage::text("Zoom the timeline around the current position. Use the mouse wheel over the timeline to zoom around the pointer."));
    zoom->setMaximumWidth(140);
    std::vector<Time> spans{duration};
    // Gradual doubling, not four coarse presets. A millisecond-wide window
    // is useful for placing boundaries; actual video frames still have their own timestamps.
    while(spans.back()>1000) spans.push_back(std::max<Time>(1000,spans.back()/2));
    zoom->setRange(0,int(spans.size())-1);
    zoomRow->addWidget(zoom);
    auto* zoomIn=button(zoomRow,QStringLiteral("+"));
    QObject::connect(zoomOut,&QPushButton::clicked,&dialog,[=]{zoom->setValue(zoom->value()-1);});
    QObject::connect(zoomIn,&QPushButton::clicked,&dialog,[=]{zoom->setValue(zoom->value()+1);});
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
    auto* importMarks = button(cutHeader, UILanguage::text("Import…"));
    auto* saveMarks = button(cutHeader, UILanguage::text("Save marks to file…"));
    auto* resetMarks = button(cutHeader, UILanguage::text("Reset"));
    importMarks->setToolTip(UILanguage::text("Paste times or open a file to choose the parts to keep or cut."));
    saveMarks->setToolTip(UILanguage::text("Save final video marks to a separate file."));
    auto* cutTrack = new Timeline(review.output, duration, QColor("#369268"), &dialog);
    cutTrack->setAccessibleName(UILanguage::text("Final video timeline"));
    cutTrack->points=&review.editMarkers;
    cutTrack->setToolTip(UILanguage::text("Click to select. Double-click to cut or restore. Drag a marker to move it."));
    trackLayout->addWidget(cutTrack);
    auto* markerRow = new QHBoxLayout;
    trackLayout->addLayout(markerRow);
    auto* addMarker=button(markerRow, UILanguage::text("Add marker (M)"));
    auto* deleteMarker=button(markerRow, UILanguage::text("Delete marker (Del)"));
    auto* selectionLabel=new QLabel(&dialog);
    markerRow->addWidget(selectionLabel,1);
    auto* fragmentAction=button(markerRow,UILanguage::text("Cut fragment (D)"));
    QPixmap scissors(20,20);scissors.fill(Qt::transparent);
    {
        QPainter p(&scissors);p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(fragmentAction->palette().buttonText().color(),1.7,Qt::SolidLine,Qt::RoundCap));
        p.drawEllipse(QRectF(2,12,6,6));p.drawEllipse(QRectF(12,12,6,6));
        p.drawLine(QPointF(6,12),QPointF(16,2));p.drawLine(QPointF(14,12),QPointF(4,2));
    }
    fragmentAction->setIcon(QIcon(scissors));
    auto* markerHelp=button(markerRow,UILanguage::text("Keys (F1)"));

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
    auto* motionDetails=button(motionHeader,UILanguage::text("Adjust motion…"));
    motionMode->hide();scan->hide();motionActions->hide();
    QObject::connect(motionDetails,&QPushButton::clicked,&dialog,[=]{
        const bool show=!motionMode->isVisible();
        motionMode->setVisible(show);scan->setVisible(show);motionActions->setVisible(show);
    });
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
    auto* freezeAdd = button(freezeRow, UILanguage::text("Freeze selected fragment…"));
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
    auto* apply = buttons->addButton(UILanguage::text("Save and apply (Ctrl+S)"), QDialogButtonBox::AcceptRole);
    footer->addWidget(buttons);
    apply->setToolTip(UILanguage::text("Save the final video ranges, motion mode and frozen areas for this source."));

    Time position = 0;
    QMediaPlayer player(&dialog);
    QAudioOutput audio(&dialog);
    QVideoSink sink(&dialog);
    player.setAudioOutput(&audio);
    player.setVideoSink(&sink);
    player.setSource(QUrl::fromLocalFile(source));
    bool playing=false;
    std::optional<Time> pendingPlay;
    auto stopPlayback = [&] {
        playing=false;
        pendingPlay.reset();
        player.pause();
        play->setText(UILanguage::text("Play"));
    };
    struct Drawing {
        Range range;
        int replace;
    };
    std::optional<Drawing> drawing;
    Preview preview(source, frameSize, [&](QImage image, const std::vector<MotionMap::Freeze>& visible) {
        if(!playing)video->present(image, visible);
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
    QObject::connect(zoom, &QSlider::valueChanged, &dialog, [&](int index) {
        if (index < 0 || index >= int(spans.size())) return;
        span = std::min(duration, spans[index]);
        showWindow(position - span / 2);
    });
    auto wheelZoom=[&](Time anchor,double fraction,int steps){
        const int index=std::clamp(zoom->value()+steps,0,zoom->maximum());
        if(index==zoom->value())return;
        const QSignalBlocker block(zoom);
        zoom->setValue(index);span=spans[index];
        showWindow(anchor-std::llround(span*fraction));
    };
    cutTrack->zoomAt=wheelZoom;motionTrack->zoomAt=wheelZoom;
    QObject::connect(pan, &QScrollBar::valueChanged, &dialog, [&](int value) {
        stopPlayback();
        showWindow(std::llround(double(value) * double(duration - span) / 10000000.0));
    });
    auto updatePosition = [&](Time time) {
        position = std::clamp<Time>(time, 0, duration);
        if (position < firstVisible || position > firstVisible + span) showWindow(position - span / 2);
        timeLabel->setText(stamp(position) + " / " + stamp(duration));
        cutTrack->position(position);
        motionTrack->position(position);
    };
    auto seek = [&](Time time) {
        updatePosition(time);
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
    auto selectionKept=[&]{
        if(!cutTrack->chosen)return false;
        const auto kept=MotionMap::keptRanges(review,duration);const auto selected=*cutTrack->chosen;
        return std::any_of(kept.begin(),kept.end(),[&](Range r){return selected.start>=r.start && selected.end<=r.end;});
    };
    auto refreshSelection=[&] {
        fragmentAction->setEnabled(cutTrack->chosen.has_value() && !drawing);
        freezeAdd->setEnabled(cutTrack->chosen.has_value() && !drawing);
        const bool cut=cutTrack->chosen && !selectionKept();
        fragmentAction->setText(UILanguage::text(cut ? "Keep fragment (S)" : "Cut fragment (D)"));
        fragmentAction->setToolTip(UILanguage::text(cut ? "Mark fragment to keep (S)" : "Mark fragment to cut (D)"));
        fragmentAction->setStyleSheet(cut ? QStringLiteral("QPushButton { background-color: #9e4145; color: white; }") : QString());
        deleteMarker->setEnabled(cutTrack->picked && *cutTrack->picked>0 && *cutTrack->picked<duration);
        selectionLabel->setText(cutTrack->chosen ? UILanguage::text("Selected: %1").arg(rangeLabel(*cutTrack->chosen)) : UILanguage::text("Green: keep · Red: cut"));
    };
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
        resetMarks->setEnabled(!review.output.empty() || !review.editMarkers.empty() || review.cutMode == MotionMap::CutMode::KeepOnly);
        refreshSelection();
        apply->setEnabled(!kept.empty() && !drawing);
    };
    auto refreshFreezes = [&](int selected) {
        const QSignalBlocker block(freezeEnabled);
        freezeEnabled->setChecked(review.freezeEnabled);
        freezeList->clear();
        for (const auto& freeze : review.freezes) freezeList->addItem(rangeLabel(freeze.range));
        if (review.freezes.empty()) freezeList->addItem(UILanguage::text("No frozen areas"));
        else freezeList->setCurrentIndex(std::clamp(selected, 0, int(review.freezes.size()) - 1));
        freezeList->setVisible(!review.freezes.empty());
        freezeActions->setVisible(!review.freezes.empty());
        freezeEnabled->setVisible(!review.freezes.empty());
        refresh();
    };
    auto refreshModes = [&] {
        const QSignalBlocker motionBlock(motionMode);
        motionMode->setCurrentIndex(review.automatic ? 0 : 1);
        refresh();
    };
    const auto marksDir = QFileInfo(captureReport.isEmpty() ? source : captureReport).absolutePath();
    struct CutEdit { std::vector<Range> output; std::vector<Time> points; MotionMap::CutMode mode; };
    std::vector<CutEdit> undo,redo;
    auto snapshot=[&]{return CutEdit{review.output,review.editMarkers,review.cutMode};};
    auto checkpoint=[&]{undo.push_back(snapshot());if(undo.size()>100)undo.erase(undo.begin());redo.clear();};
    auto restore=[&](std::vector<CutEdit>& from,std::vector<CutEdit>& to) {
        if(from.empty())return;
        to.push_back(snapshot());auto edit=std::move(from.back());from.pop_back();
        review.output=std::move(edit.output);review.editMarkers=std::move(edit.points);review.cutMode=edit.mode;
        cutTrack->clearChoice();refreshModes();
    };
    cutTrack->beforeEdit=checkpoint;
    cutTrack->selectionChanged=refreshSelection;
    auto replaceCuts = [&](std::vector<Range> marks, bool keep) {
        checkpoint();
        review.editMarkers.clear();
        cutTrack->clearChoice();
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
    cutTrack->seek = [&](Time t){stopPlayback();seek(t);};
    motionTrack->seek = cutTrack->seek;
    cutTrack->changed = refresh;
    motionTrack->changed = [&] {
        review.automatic = false;
        refreshModes();
    };
    QObject::connect(motionMode, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        review.automatic = index == 0;
        refresh();
    });

    // Normal playback is driven by the media clock and decoded video frames,
    // not repeated random seeks at five frames per second. Exact paused seeks
    // and freeze-anchor images still use the existing independent decoder.
    std::map<Time,QImage> playbackAnchors;
    auto prepareAnchors=[&] {
        if(!review.freezeEnabled)return;
        HardwareDecoder decoder;bool opened=false;
        for(const auto& freeze:review.freezes) {
            if(playbackAnchors.count(freeze.range.start))continue;
            if(!opened){opened=decoder.openVideo(source.toUtf8().toStdString(),false,false);if(!opened)return;}
            cv::Mat frame;
            if(decoder.previewFrame(double(freeze.range.start)/second,frame))
                playbackAnchors.emplace(freeze.range.start,
                    QImage(frame.data,frame.cols,frame.rows,int(frame.step),QImage::Format_BGR888)
                        .scaled(1000,600,Qt::KeepAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32));
        }
    };
    QObject::connect(&player,&QMediaPlayer::positionChanged,&dialog,[&](qint64 ms){
        if(playing)updatePosition(ms*1000);
    });
    QObject::connect(&sink,&QVideoSink::videoFrameChanged,&dialog,[&](const QVideoFrame& frame){
        if(!playing || !frame.isValid())return;
        auto image=frame.toImage().scaled(1000,600,Qt::KeepAspectRatio,Qt::FastTransformation).convertToFormat(QImage::Format_RGB32);
        if(image.isNull())return;
        std::vector<MotionMap::Freeze> visible;
        if(review.freezeEnabled) {
            QPainter paint(&image);
            for(const auto& freeze:review.freezes) {
                if(position<freeze.range.start || position>=freeze.range.end)continue;
                auto anchor=playbackAnchors.find(freeze.range.start);
                if(anchor==playbackAnchors.end())continue;
                const double sx=double(image.width())/frameSize.width(),sy=double(image.height())/frameSize.height();
                const auto r=freeze.rect;
                const QRectF target(r.x()*sx,r.y()*sy,r.width()*sx,r.height()*sy);
                const double ax=double(anchor->second.width())/frameSize.width(),ay=double(anchor->second.height())/frameSize.height();
                paint.drawImage(target,anchor->second,QRectF(r.x()*ax,r.y()*ay,r.width()*ax,r.height()*ay));
                visible.push_back(freeze);
            }
        }
        video->present(image,visible);
    });
    QObject::connect(&player,&QMediaPlayer::mediaStatusChanged,&dialog,[&](QMediaPlayer::MediaStatus state){
        if(state==QMediaPlayer::EndOfMedia && playing){stopPlayback();seek(duration);}
        else if((state==QMediaPlayer::LoadedMedia || state==QMediaPlayer::BufferedMedia) && pendingPlay && playing) {
            const Time here=*pendingPlay;pendingPlay.reset();player.setPosition(here/1000);player.play();
        }
    });
    QObject::connect(&player,&QMediaPlayer::errorOccurred,&dialog,[&](QMediaPlayer::Error,const QString& error){
        stopPlayback();status->setText(UILanguage::text("Playback error: %1").arg(error));
    });
    auto togglePlayback = [&] {
        if (drawing) return;
        if (playing) { stopPlayback();seek(position);return; }
        if (position == duration) seek(0);
        if(player.mediaStatus()==QMediaPlayer::InvalidMedia) {
            status->setText(UILanguage::text("Playback error: %1").arg(player.errorString()));return;
        }
        prepareAnchors();
        playing=true;
        if(player.mediaStatus()==QMediaPlayer::LoadingMedia || player.mediaStatus()==QMediaPlayer::NoMedia) {
            pendingPlay=position;
        } else {
            player.setPosition(position/1000);
            player.play();
        }
        play->setText(UILanguage::text("Pause"));
    };
    auto step = [&](Time distance) {
        if (!drawing) {stopPlayback();seek(std::clamp(position + distance, Time(0), Time(duration)));}
    };
    QObject::connect(play, &QPushButton::clicked, &dialog, togglePlayback);
    const Time frameStep=info.frameRate>0 ? std::max<Time>(1,std::llround(second/info.frameRate)) : 33333;
    auto jumpFrame=[&](bool next) {
        if(drawing)return;
        if(keyframes.size()<2){step(next?frameStep:-frameStep);return;}
        if(next) {
            const auto i=std::upper_bound(keyframes.begin(),keyframes.end(),position);
            if(i!=keyframes.end())step(*i-position);else step(duration-position);
        } else {
            const auto i=std::lower_bound(keyframes.begin(),keyframes.end(),position);
            if(i!=keyframes.begin())step(*std::prev(i)-position);else step(-position);
        }
    };
    QObject::connect(back, &QPushButton::clicked, &dialog, [&] { jumpFrame(false); });
    QObject::connect(forward, &QPushButton::clicked, &dialog, [&] { jumpFrame(true); });
    auto prevMark=[&]{if(!drawing){stopPlayback();cutTrack->jump(false);}};
    auto nextMark=[&]{if(!drawing){stopPlayback();cutTrack->jump(true);}};
    QObject::connect(previous, &QPushButton::clicked, &dialog, prevMark);
    QObject::connect(next, &QPushButton::clicked, &dialog, nextMark);
    auto markHere=[&]{if(!drawing){stopPlayback();cutTrack->addPoint(position);}};
    auto eraseHere=[&]{if(!drawing){stopPlayback();cutTrack->erasePoint();}};
    auto setKept=[&](bool keep){
        if(drawing || !cutTrack->chosen)return;
        stopPlayback();cutTrack->setFragment(keep == (review.cutMode==MotionMap::CutMode::KeepOnly));
    };
    cutTrack->setKept=setKept;
    QObject::connect(fragmentAction,&QPushButton::clicked,&dialog,[&]{setKept(!selectionKept());});
    QObject::connect(addMarker,&QPushButton::clicked,&dialog,markHere);
    QObject::connect(deleteMarker,&QPushButton::clicked,&dialog,eraseHere);
    cutTrack->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(cutTrack,&QWidget::customContextMenuRequested,&dialog,[&](QPoint at){
        cutTrack->selectAtPixel(at.x());
        QMenu menu(&dialog);
        auto* add=menu.addAction(UILanguage::text("Add marker (M)"));
        auto* del=menu.addAction(UILanguage::text("Delete marker (Del)"));
        auto* keep=menu.addAction(UILanguage::text("Keep fragment (S)"));
        auto* cut=menu.addAction(UILanguage::text("Cut fragment (D)"));
        del->setEnabled(deleteMarker->isEnabled());
        keep->setEnabled(cutTrack->chosen.has_value());cut->setEnabled(keep->isEnabled());
        auto* action=menu.exec(cutTrack->mapToGlobal(at));
        if(action==add)markHere();else if(action==del)eraseHere();else if(action==keep)setKept(true);else if(action==cut)setKept(false);
    });
    auto showKeys=[&]{
        stopPlayback();
        QMessageBox::information(&dialog,UILanguage::text("Keyboard shortcuts"),UILanguage::text("M: add marker\nDelete: remove selected marker\nD / S: cut / keep selected fragment\nTab / Shift+Tab: next / previous marker\nSpace: play / pause\nLeft / Right: previous / next keyframe (if indexed)\nCtrl+Left / Ctrl+Right: move one nominal frame\nCtrl+Z / Ctrl+Y: undo / redo\nHome / End: start / end\nCtrl+S: save and apply"));
    };
    QObject::connect(markerHelp,&QPushButton::clicked,&dialog,showKeys);
    auto shortcut = [&](const QKeySequence& key, const std::function<void()>& action) {
        auto* result = new QShortcut(key, &dialog);
        result->setContext(Qt::WindowShortcut);
        QObject::connect(result, &QShortcut::activated, &dialog, action);
    };
    shortcut(Qt::Key_Left, [&] { jumpFrame(false); });
    shortcut(Qt::Key_Right, [&] { jumpFrame(true); });
    shortcut(Qt::CTRL | Qt::Key_Left, [&] { stopPlayback();step(-frameStep); });
    shortcut(Qt::CTRL | Qt::Key_Right, [&] { stopPlayback();step(frameStep); });
    shortcut(Qt::Key_M, markHere);
    shortcut(0x042c, markHere); // Russian keyboard: physical M (Ь)
    shortcut(Qt::Key_Delete, eraseHere);
    shortcut(Qt::Key_D,[&]{setKept(false);});
    shortcut(0x0412,[&]{setKept(false);}); // physical D (В)
    shortcut(Qt::Key_S,[&]{setKept(true);});
    shortcut(0x042b,[&]{setKept(true);}); // physical S (Ы)
    MarkerNavigation markerNavigation(&dialog,prevMark,nextMark,togglePlayback);
    shortcut(Qt::Key_Home,[&]{if(!drawing){stopPlayback();seek(0);}});
    shortcut(Qt::Key_End,[&]{if(!drawing){stopPlayback();seek(duration);}});
    shortcut(Qt::CTRL | Qt::Key_Z,[&]{if(!drawing)restore(undo,redo);});
    shortcut(Qt::CTRL | Qt::Key_Y,[&]{if(!drawing)restore(redo,undo);});
    shortcut(Qt::CTRL | Qt::Key_S,[&]{if(!drawing && apply->isEnabled())apply->click();});
    shortcut(Qt::Key_F1,showKeys);
    shortcut(Qt::SHIFT | Qt::Key_Left,[&]{step(-10*second);});
    shortcut(Qt::SHIFT | Qt::Key_Right,[&]{step(10*second);});
    shortcut(Qt::Key_Plus,[&]{if(!drawing)zoom->setValue(zoom->value()+1);});
    shortcut(Qt::Key_Minus,[&]{if(!drawing)zoom->setValue(zoom->value()-1);});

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
        const auto chosen=cutTrack->chosen;
        if(!chosen) {
            QMessageBox::information(&dialog,UILanguage::text("Freeze area interval"),UILanguage::text("First select a fragment on the final video timeline."));
            return;
        }
        beginDrawing(*chosen,-1);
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
    showWindow(0);
    seek(0);
    video->setFocus();
    const bool accepted = dialog.exec() == QDialog::Accepted;
    stopPlayback();
    player.stop();
    player.setAudioOutput(nullptr);
    player.setVideoSink(nullptr);
    return accepted;
}
