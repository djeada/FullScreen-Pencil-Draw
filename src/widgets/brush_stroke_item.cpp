/**
 * @file brush_stroke_item.cpp
 * @brief BrushStrokeItem implementation.
 */
#include "brush_stroke_item.h"
#include <QPainter>
#include <QPainterPathStroker>
#include <QtMath>
#include <algorithm>

namespace {
constexpr int MAX_BUFFER_DIM = 16384;
constexpr qreal GROW_FACTOR = 1.5;
} // namespace

BrushStrokeItem::BrushStrokeItem(const BrushTip &tip, qreal size,
                                 const QColor &color, qreal opacity,
                                 QGraphicsItem *parent)
    : QGraphicsItem(parent), tip_(tip), brushSize_(size), color_(color),
      opacity_(opacity) {
  tipImage_ = tip_.renderTip(brushSize_, color_, opacity_);
}

BrushStrokeItem::~BrushStrokeItem() = default;

void BrushStrokeItem::addPoint(const QPointF &scenePoint) {
  // Convert scene-point to item-local coordinates
  QPointF local = mapFromScene(scenePoint);

  // Determine spacing: distance between consecutive stamps. The chisel is a
  // thin blade, which needs close stamps to leave a solid ribbon.
  const qreal factor = tip_.shape() == BrushTipShape::Chisel
                           ? qMin(tip_.stampSpacing(), 0.06)
                           : tip_.stampSpacing();
  qreal spacing = qMax(1.0, brushSize_ * factor);

  if (points_.isEmpty()) {
    points_.append(local);
    initBuffer(local);
    stampPoint(local);
    shape_ = QPainterPath();
    update();
    return;
  }

  const QPointF prev = points_.last();
  const qreal dist = QLineF(prev, local).length();
  if (dist < spacing)
    return; // not far enough for a new stamp

  // Grow the raster buffer only when the new stamp would leave it.
  if (!bounds_
           .adjusted(tipImage_.width() / 2.0, tipImage_.height() / 2.0,
                     -tipImage_.width() / 2.0, -tipImage_.height() / 2.0)
           .contains(local)) {
    expandBuffer(local);
  }

  // A fast pointer jumps far between events: stamp all the way, or the
  // stroke comes out as a row of dots.
  const int steps = qCeil(dist / spacing);
  for (int i = 1; i <= steps; ++i) {
    const QPointF p = prev + (local - prev) * (qreal(i) / steps);
    points_.append(p);
    stampPoint(p);
  }
  shape_ = QPainterPath();
  update();
}

void BrushStrokeItem::finishStroke() {
  if (buffer_.isNull() || points_.isEmpty())
    return;
  const qreal r = stampRadius();
  QRectF inked;
  for (const QPointF &p : points_)
    inked |= QRectF(p.x() - r, p.y() - r, 2 * r, 2 * r);
  // Whole buffer pixels, so nothing is resampled.
  const QRect area = inked.translated(-bounds_.topLeft())
                         .toAlignedRect()
                         .intersected(buffer_.rect());
  if (area.isEmpty() || area == buffer_.rect())
    return;
  prepareGeometryChange();
  buffer_ = buffer_.copy(area);
  bounds_ =
      QRectF(bounds_.topLeft() + QPointF(area.topLeft()), QSizeF(area.size()));
  update();
}

void BrushStrokeItem::setColor(const QColor &color) {
  if (color == color_)
    return;
  color_ = color;
  tipImage_ = tip_.renderTip(brushSize_, color_, opacity_);
  if (!buffer_.isNull()) {
    QPainter painter(&buffer_);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(buffer_.rect(), QColor(color_.rgb()));
  }
  update();
}

void BrushStrokeItem::restore(const QVector<QPointF> &points,
                              const QImage &image, const QRectF &imageRect) {
  prepareGeometryChange();
  points_ = points;
  buffer_ = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  bounds_ = QRectF(imageRect.topLeft(), QSizeF(buffer_.size()));
  shape_ = QPainterPath();
  update();
}

void BrushStrokeItem::setImage(const QImage &image) {
  if (image.size() != buffer_.size())
    prepareGeometryChange();
  buffer_ = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  bounds_ = QRectF(bounds_.topLeft(), QSizeF(buffer_.size()));
  update();
}

QRectF BrushStrokeItem::boundingRect() const { return bounds_; }

QPainterPath BrushStrokeItem::shape() const {
  if (points_.isEmpty())
    return QGraphicsItem::shape();
  if (shape_.isEmpty()) {
    const qreal width = qMax<qreal>(brushSize_, 2.0);
    // Stamps are far denser than hit testing needs.
    QPainterPath line(points_.first());
    QPointF last = points_.first();
    for (const QPointF &p : points_) {
      if (QLineF(last, p).length() >= width / 4.0) {
        line.lineTo(p);
        last = p;
      }
    }
    line.lineTo(points_.last() + QPointF(0.01, 0.01));
    QPainterPathStroker stroker;
    stroker.setWidth(width * 1.1);
    stroker.setCapStyle(Qt::RoundCap);
    stroker.setJoinStyle(Qt::RoundJoin);
    shape_ = stroker.createStroke(line);
    shape_.setFillRule(Qt::WindingFill);
  }
  return shape_;
}

void BrushStrokeItem::paint(QPainter *painter,
                            const QStyleOptionGraphicsItem * /*option*/,
                            QWidget * /*widget*/) {
  if (buffer_.isNull())
    return;
  painter->drawImage(bounds_.topLeft(), buffer_);
}

qreal BrushStrokeItem::stampRadius() const {
  return qMax<qreal>(tipImage_.width(), tipImage_.height()) / 2.0 + MARGIN;
}

void BrushStrokeItem::initBuffer(const QPointF &p) {
  qreal r = stampRadius();
  QRectF rect(p.x() - r, p.y() - r, 2 * r, 2 * r);
  allocateBuffer(rect);
}

void BrushStrokeItem::expandBuffer(const QPointF &p) {
  qreal r = stampRadius();
  QRectF needed(
      qMin(p.x(), bounds_.left()) - r, qMin(p.y(), bounds_.top()) - r,
      qMax(p.x(), bounds_.right()) - qMin(p.x(), bounds_.left()) + 2 * r,
      qMax(p.y(), bounds_.bottom()) - qMin(p.y(), bounds_.top()) + 2 * r);

  // Grow generously so expansions stay rare.
  qreal extraW = needed.width() * (GROW_FACTOR - 1.0);
  qreal extraH = needed.height() * (GROW_FACTOR - 1.0);
  needed.adjust(-extraW / 2.0, -extraH / 2.0, extraW / 2.0, extraH / 2.0);

  allocateBuffer(needed);
}

void BrushStrokeItem::allocateBuffer(const QRectF &desired) {
  // Clamp to the maximum buffer dimension; content beyond the clamp is
  // cropped consistently because bounds_ always mirrors the buffer rect.
  QRectF rect = desired;
  if (rect.width() > MAX_BUFFER_DIM) {
    qreal left =
        qMax(desired.left(), bounds_.center().x() - MAX_BUFFER_DIM / 2.0);
    left = qMin(left, desired.right() - MAX_BUFFER_DIM);
    rect.setLeft(left);
    rect.setWidth(MAX_BUFFER_DIM);
  }
  if (rect.height() > MAX_BUFFER_DIM) {
    qreal top =
        qMax(desired.top(), bounds_.center().y() - MAX_BUFFER_DIM / 2.0);
    top = qMin(top, desired.bottom() - MAX_BUFFER_DIM);
    rect.setTop(top);
    rect.setHeight(MAX_BUFFER_DIM);
  }

  int w = qMax(1, static_cast<int>(qCeil(rect.width())));
  int h = qMax(1, static_cast<int>(qCeil(rect.height())));

  // Qt requires prepareGeometryChange BEFORE the bounding rect changes.
  prepareGeometryChange();
  QImage previous = buffer_;
  QRectF previousBounds = bounds_;

  bounds_ = QRectF(rect.topLeft(), QSizeF(w, h));
  buffer_ = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
  buffer_.fill(Qt::transparent);

  if (!previous.isNull()) {
    QPainter p(&buffer_);
    p.drawImage(previousBounds.topLeft() - bounds_.topLeft(), previous);
    p.end();
  }
}

void BrushStrokeItem::stampPoint(const QPointF &p) {
  if (buffer_.isNull())
    return;
  QPainter pnt(&buffer_);
  pnt.setRenderHint(QPainter::Antialiasing);
  qreal px = p.x() - bounds_.left() - tipImage_.width() / 2.0;
  qreal py = p.y() - bounds_.top() - tipImage_.height() / 2.0;
  pnt.drawImage(QPointF(px, py), tipImage_);
}
