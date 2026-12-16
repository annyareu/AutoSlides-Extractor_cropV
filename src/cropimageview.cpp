#include "uilanguage.h"
#include "cropimageview.h"
#include <QPainter>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QPen>
#include <QBrush>
#include <QRegion>
#include <cmath>
#include <algorithm>

CropImageView::CropImageView(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(320, 240);
    // Background is dark so letterboxing is visible.
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, QColor(30, 30, 30));
    setPalette(pal);
}

void CropImageView::setImage(const QPixmap& pixmap)
{
    m_pixmap = pixmap;
    clearSelection();
    update();
}

void CropImageView::setSelectionMode(bool enabled)
{
    if (m_selectionMode == enabled) {
        return;
    }
    m_selectionMode = enabled;
    if (!enabled) {
        m_dragging = false;
    }
    setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
    update();
}

void CropImageView::setInitialSelection(const QRect& imageRect)
{
    if (m_pixmap.isNull()) {
        m_selectionImageRect = QRect();
        return;
    }
    QRect r = imageRect;
    r = r.intersected(m_pixmap.rect());
    if (r.width() <= 0 || r.height() <= 0) {
        m_selectionImageRect = QRect();
    } else {
        m_selectionImageRect = r;
    }
    update();
}

QRect CropImageView::selectionImageRect() const
{
    return m_selectionImageRect;
}

bool CropImageView::hasSelection() const
{
    return m_selectionImageRect.isValid()
        && m_selectionImageRect.width() > 0
        && m_selectionImageRect.height() > 0;
}

void CropImageView::clearSelection()
{
    m_selectionImageRect = QRect();
    m_dragging = false;
    update();
}

void CropImageView::setAnalysisOverlays(const QVector<QRect>& includes, const QVector<QRect>& exclusions,
                                        int editingRow)
{
    m_analysisOverlayMode = true;
    m_analysisEditingRow = editingRow;
    m_includeOverlays = includes;
    m_excludeOverlays = exclusions;
    update();
}

void CropImageView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    update();
}

QRect CropImageView::imageDisplayRect() const
{
    if (m_pixmap.isNull()) {
        return QRect();
    }
    QSize avail = size();
    QSize imgSize = m_pixmap.size();
    QSize scaled = imgSize.scaled(avail, Qt::KeepAspectRatio);

    int x = (avail.width() - scaled.width()) / 2;
    int y = (avail.height() - scaled.height()) / 2;
    return QRect(QPoint(x, y), scaled);
}

QRect CropImageView::widgetRectToImageRect(const QRect& wr) const
{
    if (m_pixmap.isNull()) {
        return QRect();
    }
    QRect display = imageDisplayRect();
    if (display.isEmpty()) {
        return QRect();
    }

    qreal sx = static_cast<qreal>(m_pixmap.width()) / display.width();
    qreal sy = static_cast<qreal>(m_pixmap.height()) / display.height();

    int ix = static_cast<int>(std::round((wr.x() - display.x()) * sx));
    int iy = static_cast<int>(std::round((wr.y() - display.y()) * sy));
    int iw = static_cast<int>(std::round(wr.width() * sx));
    int ih = static_cast<int>(std::round(wr.height() * sy));

    QRect out(ix, iy, iw, ih);
    return out.intersected(m_pixmap.rect());
}

QRect CropImageView::imageRectToWidgetRect(const QRect& ir) const
{
    if (m_pixmap.isNull()) {
        return QRect();
    }
    QRect display = imageDisplayRect();
    if (display.isEmpty()) {
        return QRect();
    }

    qreal sx = static_cast<qreal>(display.width()) / m_pixmap.width();
    qreal sy = static_cast<qreal>(display.height()) / m_pixmap.height();

    int wx = display.x() + static_cast<int>(std::round(ir.x() * sx));
    int wy = display.y() + static_cast<int>(std::round(ir.y() * sy));
    int ww = static_cast<int>(std::round(ir.width() * sx));
    int wh = static_cast<int>(std::round(ir.height() * sy));

    return QRect(wx, wy, ww, wh);
}

QRect CropImageView::normalizedClampedWidgetRect(const QPoint& a, const QPoint& b) const
{
    QRect display = imageDisplayRect();
    if (display.isEmpty()) {
        return QRect();
    }

    auto clamp = [&](QPoint p) {
        p.setX(std::clamp(p.x(), display.left(), display.x() + display.width()));
        p.setY(std::clamp(p.y(), display.top(), display.y() + display.height()));
        return p;
    };

    QPoint ca = clamp(a);
    QPoint cb = clamp(b);

    int x1 = std::min(ca.x(), cb.x());
    int y1 = std::min(ca.y(), cb.y());
    int x2 = std::max(ca.x(), cb.x());
    int y2 = std::max(ca.y(), cb.y());

    return QRect(x1, y1, x2 - x1, y2 - y1);
}

void CropImageView::paintEvent(QPaintEvent* /*event*/)
{
    QPainter p(this);
    p.fillRect(rect(), palette().window());

    if (m_pixmap.isNull()) {
        p.setPen(QColor(180, 180, 180));
        p.drawText(rect(), Qt::AlignCenter, UILanguage::text("No image"));
        return;
    }

    QRect display = imageDisplayRect();
    p.drawPixmap(display, m_pixmap);

    // Determine which rect to draw: live drag or stored selection.
    QRect overlayWidget;
    if (m_dragging && m_dragMode == DragMode::Draw) {
        overlayWidget = normalizedClampedWidgetRect(m_dragStart, m_dragCurrent);
    } else if (hasSelection()) {
        overlayWidget = imageRectToWidgetRect(m_selectionImageRect).intersected(display);
    }

    auto drawHandles = [&] {
        if (!m_selectionMode || overlayWidget.isEmpty()) return;
        const int xs[] = {overlayWidget.left(), overlayWidget.center().x(), overlayWidget.right()};
        const int ys[] = {overlayWidget.top(), overlayWidget.center().y(), overlayWidget.bottom()};
        p.save();
        p.setPen(QPen(QColor(33, 150, 243), 1));
        p.setBrush(Qt::white);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                if (i != 1 || j != 1) p.drawRect(QRect(xs[i] - 3, ys[j] - 3, 6, 6));
        p.restore();
    };

    if (m_analysisOverlayMode) {
        // Render the live selection in place of the old rectangle while editing.
        auto areaRect = [&](const QVector<QRect>& regions, int i, int offset) {
            return (m_analysisEditingRow == offset + i
                        ? overlayWidget : imageRectToWidgetRect(regions[i])).intersected(display);
        };
        QRegion usable;
        if (m_includeOverlays.isEmpty()) usable = QRegion(display);
        for (int i = 0; i < m_includeOverlays.size(); ++i)
            usable = usable.united(QRegion(areaRect(m_includeOverlays, i, 0)));
        for (int i = 0; i < m_excludeOverlays.size(); ++i)
            usable = usable.subtracted(QRegion(areaRect(m_excludeOverlays, i, int(m_includeOverlays.size()))));
        p.save();
        p.setClipRegion(QRegion(display).subtracted(usable));
        p.fillRect(display, QColor(0, 0, 0, 100));
        p.restore();
        auto drawRegions = [&](const QVector<QRect>& regions, const QColor& color, const QString& prefix, int offset) {
            p.setPen(QPen(color, 2));
            for (int i = 0; i < regions.size(); ++i) {
                const QRect r = areaRect(regions, i, offset);
                if (r.isEmpty()) continue;
                p.drawRect(r.adjusted(0, 0, -1, -1));
                p.drawText(r.adjusted(5, 3, -3, -3), Qt::AlignLeft | Qt::AlignTop,
                           prefix + QString::number(i + 1));
            }
        };
        drawRegions(m_includeOverlays, QColor(30, 210, 95), UILanguage::text("Include "), 0);
        drawRegions(m_excludeOverlays, QColor(245, 70, 70), UILanguage::text("Exclude "), int(m_includeOverlays.size()));
        if (!overlayWidget.isEmpty()) {
            QPen pen(QColor(33, 150, 243), 2, Qt::DashLine);
            p.setPen(pen);
            p.drawRect(overlayWidget.adjusted(0, 0, -1, -1));
            drawHandles();
        }
        return;
    }

    if (m_selectionMode || hasSelection()) {
        // Dim outside selection, draw bounding box.
        if (overlayWidget.isValid() && overlayWidget.width() > 0 && overlayWidget.height() > 0) {
            QRegion outside(display);
            outside = outside.subtracted(QRegion(overlayWidget));
            p.save();
            p.setClipRegion(outside);
            p.fillRect(display, QColor(0, 0, 0, 120));
            p.restore();

            QPen pen(QColor(255, 255, 255));
            pen.setWidth(1);
            p.setPen(pen);
            p.drawRect(overlayWidget.adjusted(0, 0, -1, -1));

            // Inner accent line for visibility.
            QPen accent(QColor(33, 150, 243));
            accent.setStyle(Qt::DashLine);
            accent.setWidth(1);
            p.setPen(accent);
            p.drawRect(overlayWidget.adjusted(0, 0, -1, -1));
            drawHandles();
        } else if (m_selectionMode) {
            // Crop mode active but no selection yet — dim the whole image faintly.
            p.fillRect(display, QColor(0, 0, 0, 60));
        }
    }
}

int CropImageView::hitEdges(const QPoint& position) const
{
    if (!hasSelection()) return 0;
    const QRect r = imageRectToWidgetRect(m_selectionImageRect);
    constexpr int tolerance = 7; // widget pixels, independent of image zoom
    if (!r.adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(position)) return 0;
    int edges = 0;
    const int left = std::abs(position.x() - r.left());
    const int right = std::abs(position.x() - r.right());
    const int top = std::abs(position.y() - r.top());
    const int bottom = std::abs(position.y() - r.bottom());
    if (std::min(left, right) <= tolerance) edges |= left <= right ? LeftEdge : RightEdge;
    if (std::min(top, bottom) <= tolerance) edges |= top <= bottom ? TopEdge : BottomEdge;
    return edges;
}

void CropImageView::updateSelectionCursor(const QPoint& position)
{
    if (!m_selectionMode) { setCursor(Qt::ArrowCursor); return; }
    const int edges = m_dragging && m_dragMode == DragMode::Resize ? m_dragEdges : hitEdges(position);
    const bool horizontal = edges & (LeftEdge | RightEdge);
    const bool vertical = edges & (TopEdge | BottomEdge);
    if (m_dragging && m_dragMode == DragMode::Move) {
        setCursor(Qt::SizeAllCursor);
    } else if (horizontal && vertical) {
        const bool sameDiagonal = (bool(edges & LeftEdge) == bool(edges & TopEdge));
        setCursor(sameDiagonal ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
    } else if (horizontal) {
        setCursor(Qt::SizeHorCursor);
    } else if (vertical) {
        setCursor(Qt::SizeVerCursor);
    } else if (hasSelection() && imageRectToWidgetRect(m_selectionImageRect).contains(position)) {
        setCursor(Qt::SizeAllCursor);
    } else {
        setCursor(Qt::CrossCursor);
    }
}

void CropImageView::updateDrag(const QPoint& position)
{
    m_dragCurrent = position;
    if (m_dragMode == DragMode::Draw) return;
    const QRect display = imageDisplayRect();
    if (display.isEmpty() || m_dragInitialRect.isEmpty()) return;
    // Compute from the original rectangle on every event, avoiding accumulated
    // rounding error and preserving its exact image-pixel size while moving.
    const int dx = int(std::round(double(position.x() - m_dragStart.x()) * m_pixmap.width() / display.width()));
    const int dy = int(std::round(double(position.y() - m_dragStart.y()) * m_pixmap.height() / display.height()));
    const QRect initial = m_dragInitialRect;
    if (m_dragMode == DragMode::Move) {
        const int x = std::clamp(initial.x() + dx, 0, m_pixmap.width() - initial.width());
        const int y = std::clamp(initial.y() + dy, 0, m_pixmap.height() - initial.height());
        m_selectionImageRect = QRect(x, y, initial.width(), initial.height());
    } else {
        // Use exclusive right/bottom edges for correct clamping at image limits.
        int x0 = initial.x(), y0 = initial.y();
        int x1 = x0 + initial.width(), y1 = y0 + initial.height();
        if (m_dragEdges & LeftEdge) x0 = std::clamp(x0 + dx, 0, x1 - 1);
        if (m_dragEdges & RightEdge) x1 = std::clamp(x1 + dx, x0 + 1, m_pixmap.width());
        if (m_dragEdges & TopEdge) y0 = std::clamp(y0 + dy, 0, y1 - 1);
        if (m_dragEdges & BottomEdge) y1 = std::clamp(y1 + dy, y0 + 1, m_pixmap.height());
        m_selectionImageRect = QRect(x0, y0, x1 - x0, y1 - y0);
    }
}

void CropImageView::mousePressEvent(QMouseEvent* event)
{
    if (!m_selectionMode || event->button() != Qt::LeftButton || m_pixmap.isNull()) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_dragging = true;
    m_dragStart = event->pos();
    m_dragCurrent = event->pos();
    m_dragInitialRect = m_selectionImageRect;
    m_dragEdges = hitEdges(event->pos());
    if (m_dragEdges) m_dragMode = DragMode::Resize;
    else if (hasSelection() && imageRectToWidgetRect(m_selectionImageRect).contains(event->pos()))
        m_dragMode = DragMode::Move;
    else m_dragMode = DragMode::Draw;
    updateSelectionCursor(event->pos());
    update();
    event->accept();
}

void CropImageView::mouseMoveEvent(QMouseEvent* event)
{
    if (m_dragging) {
        updateDrag(event->pos());
        update();
    }
    updateSelectionCursor(event->pos());
}

void CropImageView::mouseReleaseEvent(QMouseEvent* event)
{
    if (!m_dragging || event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    updateDrag(event->pos());
    if (m_dragMode == DragMode::Draw) {
        const QRect r = normalizedClampedWidgetRect(m_dragStart, m_dragCurrent);
        m_selectionImageRect = (r.width() < 4 || r.height() < 4) ? QRect() : widgetRectToImageRect(r);
    }
    m_dragging = false;
    m_dragEdges = 0;
    updateSelectionCursor(event->pos());
    update();
    event->accept();
}
