/**
 * @file box_item.h
 * @brief A rectangle whose corners can be rounded.
 */
#ifndef BOX_ITEM_H
#define BOX_ITEM_H

#include <QGraphicsRectItem>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QStyle>
#include <QStyleOptionGraphicsItem>

/**
 * Every rectangle of a drawing is one of these. It keeps the type of a plain
 * rectangle, so whatever handles rectangles handles it too; only what cares
 * about the corners has to ask for the radius.
 */
class BoxItem : public QGraphicsRectItem {
public:
  /// What the "Rounded" switch gives a box.
  static constexpr qreal kRounded = 14.0;

  using QGraphicsRectItem::QGraphicsRectItem;

  /// The chosen radius. A box too small for it gets rounder ends, no more.
  qreal cornerRadius() const { return radius_; }
  void setCornerRadius(qreal radius) {
    radius = qMax<qreal>(0.0, radius);
    if (qFuzzyCompare(radius + 1.0, radius_ + 1.0))
      return;
    prepareGeometryChange();
    radius_ = radius;
    update();
  }

  /// Radius of any rectangle item; 0 for one that has square corners.
  static qreal radiusOf(const QGraphicsItem *item) {
    const auto *box = dynamic_cast<const BoxItem *>(item);
    return box ? box->radius_ : 0.0;
  }

  /// Outline of any rectangle item, in its own coordinates.
  static QPainterPath outlineOf(const QGraphicsRectItem *item) {
    QPainterPath path;
    const QRectF rect = item->rect();
    const qreal radius =
        qMin(radiusOf(item), qMin(rect.width(), rect.height()) / 2.0);
    if (radius > 0)
      path.addRoundedRect(rect, radius, radius);
    else
      path.addRect(rect);
    return path;
  }

  QPainterPath shape() const override {
    if (radius_ <= 0)
      return QGraphicsRectItem::shape();
    const QPainterPath path = outlineOf(this);
    if (pen().style() == Qt::NoPen)
      return path;
    QPainterPathStroker stroker;
    stroker.setWidth(qMax<qreal>(pen().widthF(), 0.01));
    return path.united(stroker.createStroke(path));
  }

  void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
             QWidget *widget) override {
    if (radius_ <= 0) {
      QGraphicsRectItem::paint(painter, option, widget);
      return;
    }
    painter->setPen(pen());
    painter->setBrush(brush());
    painter->drawPath(outlineOf(this));
    if (option->state & QStyle::State_Selected) {
      // As Qt marks its own selected items.
      const QRectF bounds = boundingRect();
      painter->setBrush(Qt::NoBrush);
      painter->setPen(QPen(option->palette.windowText(), 0, Qt::DashLine));
      painter->drawRect(bounds);
    }
  }

private:
  qreal radius_ = 0.0;
};

#endif // BOX_ITEM_H
