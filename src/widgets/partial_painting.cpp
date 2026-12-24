/**
 * @file partial_painting.cpp
 */
#include "partial_painting.h"
#include "../core/sketch_look.h"
#include "item_painting.h"
#include "latex_text_item.h"
#include <QGraphicsPathItem>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <cmath>

namespace {

constexpr qreal kSlowerToWrite = 1.6;
constexpr qreal kFades = 300; ///< ink of what has no lines

qreal scaleOf(const QGraphicsItem *item) {
  return std::sqrt(std::abs(item->sceneTransform().determinant()));
}

QList<QPolygonF> linesOf(const QPainterPath &path) {
  const QTransform fine = QTransform::fromScale(4, 4);
  QList<QPolygonF> lines;
  for (const QPolygonF &line : path.toSubpathPolygons(fine))
    lines.append(fine.inverted().map(line));
  return lines;
}

/// The writing up to @p done of its length, as an area to paint in.
QPainterPath written(const LatexTextItem *text, qreal done) {
  const QList<QRectF> lines = text->lineRects();
  qreal length = 0;
  for (const QRectF &line : lines)
    length += line.width();
  qreal left = length * done;
  QPainterPath area;
  for (const QRectF &line : lines) {
    if (left <= 0)
      break;
    // Tall enough for strokes that reach out of the line, but not into the
    // line below, which is not written yet.
    area.addRect(QRectF(line.left() - 6, line.top() - 3,
                        qMin(line.width() + 12, left + 6), line.height() + 3));
    left -= line.width();
  }
  return area;
}

void paintOwn(QPainter *painter, QGraphicsItem *item, qreal done) {
  if (SketchLook::suits(item)) {
    SketchLook::paint(painter, item, done);
    return;
  }
  QStyleOptionGraphicsItem option;
  option.exposedRect = item->boundingRect();
  option.state = QStyle::State_Enabled;
  if (const auto *text = dynamic_cast<LatexTextItem *>(item)) {
    painter->setClipPath(written(text, done), Qt::IntersectClip);
    item->paint(painter, &option, nullptr);
    return;
  }
  const auto *path = dynamic_cast<QGraphicsPathItem *>(item);
  if (path && path->pen().style() != Qt::NoPen) {
    if (path->brush().style() != Qt::NoBrush) {
      painter->save();
      painter->setOpacity(painter->opacity() * done);
      painter->fillPath(path->path(), path->brush());
      painter->restore();
    }
    painter->setPen(path->pen());
    painter->setBrush(Qt::NoBrush);
    qreal length = 0;
    const QList<QPolygonF> lines = linesOf(path->path());
    for (const QPolygonF &line : lines)
      length += SketchLook::lengthOf(line);
    length *= done;
    for (const QPolygonF &line : lines) {
      if (length <= 0)
        break;
      painter->drawPolyline(SketchLook::beginningOf(line, length));
      length -= SketchLook::lengthOf(line);
    }
    return;
  }
  painter->setOpacity(painter->opacity() * done);
  item->paint(painter, &option, nullptr);
}

} // namespace

qreal inkOf(const QGraphicsItem *item) {
  qreal ink = 0;
  for (const QGraphicsItem *child : item->childItems())
    ink += inkOf(child);
  if (item->flags() & QGraphicsItem::ItemHasNoContents ||
      dynamic_cast<const QGraphicsItemGroup *>(item))
    return ink;
  qreal own = 0;
  if (SketchLook::suits(item)) {
    own = SketchLook::strokesOf(item).length();
  } else if (const auto *text = dynamic_cast<const LatexTextItem *>(item)) {
    for (const QRectF &line : text->lineRects())
      own += line.width() * kSlowerToWrite;
  } else if (const auto *path = dynamic_cast<const QGraphicsPathItem *>(item)) {
    for (const QPolygonF &line : linesOf(path->path()))
      own += SketchLook::lengthOf(line);
  } else {
    own = kFades;
  }
  return ink + own * scaleOf(item);
}

void paintItemPartly(QPainter *painter, QGraphicsItem *item,
                     const QTransform &baseTransform, qreal done) {
  if (!item || !item->isVisible() || done <= 0)
    return;
  if (done >= 1) {
    paintItemTree(painter, item, baseTransform, false);
    return;
  }
  // The parts of a group follow each other.
  const QList<QGraphicsItem *> children = item->childItems();
  qreal left = inkOf(item) * done, own = inkOf(item);
  for (const QGraphicsItem *child : children)
    own -= inkOf(child);
  if (own > 0) {
    painter->save();
    painter->setWorldTransform(item->sceneTransform() * baseTransform);
    painter->setOpacity(item->effectiveOpacity());
    paintOwn(painter, item, qMin(1.0, left / own));
    painter->restore();
    left -= own;
  }
  for (QGraphicsItem *child : children) {
    if (left <= 0)
      break;
    const qreal ink = inkOf(child);
    paintItemPartly(painter, child, baseTransform,
                    ink > 0 ? qMin(1.0, left / ink) : 1.0);
    left -= ink;
  }
}
