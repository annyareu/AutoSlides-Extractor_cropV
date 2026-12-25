#pragma once
#include "editorclock.h"
#include "editsegments.h"
#include "uilanguage.h"
#include <QWidget>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QFontMetrics>
#include <QPolygon>
#include <cmath>
#include <functional>
#include <optional>

namespace Editor {
class Timeline final : public QWidget {
public:
    Timeline(std::vector<Range>& marks, Time duration, QColor color, QWidget* parent)
        : QWidget(parent), marks_(marks), duration_(duration), color_(color)
    {
        setMinimumHeight(38);
        setMouseTracking(true);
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
    void setWindow(Time first, Time last) { window_ = {first, last}; if(points)setMinimumHeight(std::max(57,44+fontMetrics().height())); update(); }
    void position(Time time) { position_ = time; update(); }
    void select(int mark) { selected_ = mark; update(); }

    void display(std::vector<Range> colored, bool showMarks = true)
    {
        colored_ = std::move(colored);
        showMarks_ = showMarks;
        if (!showMarks) selected_ = -1;
        if (!points) setToolTip(UILanguage::text(showMarks
            ? "Click to seek or select. Drag to add a range or move its edges."
            : "Automatic motion detection: blue ranges are informational. Use Adjust motion to make manual changes."));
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

    void clearAllMarkers()
    {
        if (!points) return;
        if (points->empty() && marks_.empty()) return;
        if (beforeEdit) beforeEdit();
        points->clear();
        marks_.clear();
        clearChoice();
        changed();
        update();
    }

    void invertFragments()
    {
        if (!points) return;
        if (beforeEdit) beforeEdit();
        marks_ = EditSegments::complement(marks_, duration_);
        changed();
        update();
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
                if(selected && dragTarget_) t=*dragTarget_;
                paint.setPen(QPen(selected ? QColor("#ffcf72") : QColor("#eeeeee"),selected?3:2));
                paint.drawLine(x(t),5,x(t),32);
                paint.setBrush(selected ? QColor("#ffcf72") : QColor("#eeeeee"));
                paint.drawPolygon(QPolygon({QPoint(x(t)-4,3),QPoint(x(t)+4,3),QPoint(x(t),9)}));
            }
            if(chosen && !rectangle(*chosen).isEmpty()) {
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
                if (i == selected_ && !rectangle(range).isEmpty()) paint.drawRect(rectangle(range).adjusted(0, -2, 0, 2));
            }
        }
        if (dragging_ && !rectangle(*dragging_).isEmpty()) {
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
            paintRuler(paint);
            if (dragTarget_) {
                const auto label=axisStamp(*dragTarget_);
                const int len=paint.fontMetrics().horizontalAdvance(label)+10;
                const int left=std::clamp(x(*dragTarget_)-len/2, 0, std::max(0,width()-len));
                const QRect area(left,9,len,20);
                paint.fillRect(area,QColor("#171717"));
                paint.setPen(QColor("#ffcf72"));
                paint.drawText(area,Qt::AlignCenter,label);
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        if (activated) activated();
        dragTarget_.reset();
        dragging_.reset();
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
        if (!(event->buttons() & Qt::LeftButton)) {
            const int px=qRound(event->position().x());
            bool edge=false;
            if(points) {
                for (auto t:boundaries()) {
                    if (t>0 && t<duration_ && std::abs(px-x(t))<7) {edge=true;break;}
                }
            } else if (showMarks_) {
                for (auto range:marks_) {
                    if (std::abs(px-x(range.start))<6 || std::abs(px-x(range.end))<6) {edge=true;break;}
                }
            }
            setCursor(edge ? Qt::SplitHCursor : Qt::ArrowCursor);
            return;
        }
        // Automatic detection results are an informational overlay. A drag
        // must never silently switch the video to a manual motion map.
        if (!points && !showMarks_) return;
        const int px = qRound(event->position().x());
        if (!dragging_ && std::abs(px - pressedX_) < 4) return;
        // On the final video timeline, creating a new range selection requires Shift+drag
        // so normal clicks/drags never create accidental selections. Moving an existing
        // marker boundary still works without Shift.
        if (points && !(picked && *picked > 0 && *picked < duration_) &&
            !(event->modifiers() & Qt::ShiftModifier)) {
            return;
        }
        const Time target = time(px);
        Range range{std::min(origin_, target), std::max(origin_, target)};
        if(points && picked && *picked>0 && *picked<duration_) {
            auto b=boundaries(); auto i=std::find(b.begin(),b.end(),*picked);
            if(i!=b.end() && i!=b.begin() && std::next(i)!=b.end()) {
                const auto t=std::clamp(target,*std::prev(i)+1,*std::next(i)-1);
                dragTarget_=t;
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
            dragging_.reset();dragTarget_.reset();update();return;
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
        const auto first=std::max(range.start,window_.start);
        const auto last=std::min(range.end,window_.end);
        if(first>=last)return {};
        return QRect(x(first), 9, std::max(1, x(last) - x(first)), 20);
    }

    // Aligned time ticks, with enough spacing to avoid repeated or overlapping
    // millisecond labels. The deepest zoom also shows sub-millisecond offsets
    // for the marker itself; this does not change the source frame rate.
    QString axisStamp(Time t) const {
        auto label=stamp(t);
        if(window_.end-window_.start<10000)
            label+=QString("%1").arg(qlonglong(t%1000),3,10,QChar('0'));
        return label;
    }

    void paintRuler(QPainter& paint) const {
        const auto span=window_.end-window_.start;
        if(span<=0)return;
        const auto fm=paint.fontMetrics();
        const int labelWidth=std::max(fm.horizontalAdvance(axisStamp(window_.start)),
                                      fm.horizontalAdvance(axisStamp(window_.end)));
        const int minSpacing=labelWidth+12;
        const auto tickSlots=std::max(1,(width()-12)/std::max(1,minSpacing));
        const Time target=(span-1)/tickSlots+1;
        // Prefer normal clock subdivisions (seconds, minutes and hours),
        // instead of producing odd labels such as 01:40, 03:20 and 05:00.
        constexpr Time steps[]={
            1,2,5,10,20,50,100,200,500,
            1000,2000,5000,10000,20000,50000,100000,250000,500000,
            second,2*second,5*second,10*second,15*second,30*second,
            60*second,120*second,300*second,600*second,900*second,1800*second,
            3600*second,7200*second,18000*second,43200*second,86400*second,
        };
        Time step=span;
        for(auto candidate:steps)if(candidate>=target){step=candidate;break;}
        if(span>=10000)step=std::max<Time>(1000,step);
        const int baseline=41+fm.ascent();
        paint.setPen(palette().text().color());
        int occupied=-10;
        const int rightStart=width()-fm.horizontalAdvance(axisStamp(window_.end));
        auto tick=[&](Time t,bool final) {
            const int px=x(t);paint.drawLine(px,36,px,41);
            const auto label=axisStamp(t);
            const int len=fm.horizontalAdvance(label);
            const int left=std::clamp(px-len/2,0,std::max(0,width()-len));
            if(left<occupied+6)return;
            if(!final && t!=window_.start && left+len+6>=rightStart)return;
            paint.drawText(left,baseline,label);
            occupied=left+len;
        };
        tick(window_.start,false);
        const Time rem=window_.start%step;
        const Time offset=rem ? step-rem : step;
        if(offset<span) {
            Time t=window_.start+offset;
            while(t<window_.end) {
                tick(t,false);
                if(step>=window_.end-t)break;
                t+=step;
            }
        }
        tick(window_.end,true);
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
    std::optional<Time> dragTarget_;
};

}
