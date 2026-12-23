/**
 * @file attachments.cpp
 * @brief Arrows and labels that stay with their shapes.
 */
#include "attachments.h"
#include "../core/action.h"
#include "../core/app_constants.h"
#include "../core/box_item.h"
#include "../core/item_store.h"
#include "architecture_elements.h"
#include "latex_text_item.h"
#include <QGraphicsItemGroup>
#include <QPainterPathStroker>
#include <QPointer>
#include <cmath>
#include <limits>

namespace Attachments {

namespace {

constexpr qreal kReach = 12.0; ///< how close an end must be to count

bool sameLine(const QLineF &a, const QLineF &b) {
  return QLineF(a.p1(), b.p1()).length() < 0.01 &&
         QLineF(a.p2(), b.p2()).length() < 0.01;
}

QPointF lineMiddle(const Connector &connector);

QPointF middle(const QGraphicsItem *item) {
  if (const auto *text = dynamic_cast<const LatexTextItem *>(item))
    return text->mapToScene(text->visibleCentre());
  return item->sceneBoundingRect().center();
}

QPointF lineMiddle(const Connector &connector) {
  return sceneLine(connector).pointAt(0.5);
}

/// Shapes among @p items, including those inside groups.
void collectShapes(const QList<QGraphicsItem *> &items,
                   QList<QGraphicsItem *> &shapes) {
  for (QGraphicsItem *item : items) {
    if (!item || !item->isVisible())
      continue;
    if (isShape(item))
      shapes.append(item);
    else if (dynamic_cast<QGraphicsItemGroup *>(item) && !asConnector(item))
      collectShapes(item->childItems(), shapes);
  }
}

/// The smallest shape whose outline reaches @p point.
QGraphicsItem *shapeAt(const QList<QGraphicsItem *> &shapes,
                       const QPointF &point, qreal tolerance) {
  QGraphicsItem *best = nullptr;
  qreal bestArea = std::numeric_limits<qreal>::max();
  for (QGraphicsItem *shape : shapes) {
    const QPainterPath path = outline(shape);
    const QRectF bounds = path.boundingRect();
    const qreal area = bounds.width() * bounds.height();
    if (area < bestArea && reaches(path, point, tolerance)) {
      best = shape;
      bestArea = area;
    }
  }
  return best;
}

/// The part of a shape's own coordinates it is drawn in.
QRectF localBox(const QGraphicsItem *shape) {
  if (const auto *rect = dynamic_cast<const QGraphicsRectItem *>(shape))
    return rect->rect();
  if (const auto *ellipse = dynamic_cast<const QGraphicsEllipseItem *>(shape))
    return ellipse->rect();
  if (const auto *polygon = dynamic_cast<const QGraphicsPolygonItem *>(shape))
    return polygon->polygon().boundingRect();
  return shape->boundingRect();
}

QPointF spotOf(const QGraphicsItem *shape, const QPointF &point) {
  const QRectF box = localBox(shape);
  const QPointF local = shape->mapFromScene(point) - box.topLeft();
  return QPointF(box.width() > 0 ? local.x() / box.width() : 0.5,
                 box.height() > 0 ? local.y() / box.height() : 0.5);
}

QPointF pointAt(const QGraphicsItem *shape, const QPointF &spot) {
  const QRectF box = localBox(shape);
  return shape->mapToScene(
      box.topLeft() + QPointF(spot.x() * box.width(), spot.y() * box.height()));
}

QPointF nearestOnOutline(const QPainterPath &path, const QPointF &point) {
  QPointF best = point;
  qreal bestDistance = std::numeric_limits<qreal>::max();
  const QList<QPolygonF> polygons = path.toSubpathPolygons();
  for (const QPolygonF &polygon : polygons) {
    for (int i = 1; i < polygon.size(); ++i) {
      const QPointF a = polygon.at(i - 1);
      const QPointF along = polygon.at(i) - a;
      const qreal length = QPointF::dotProduct(along, along);
      const qreal t =
          length > 0
              ? qBound(0.0, QPointF::dotProduct(point - a, along) / length, 1.0)
              : 0.0;
      const QPointF candidate = a + along * t;
      const qreal distance = QLineF(candidate, point).length();
      if (distance < bestDistance) {
        best = candidate;
        bestDistance = distance;
      }
    }
  }
  return best;
}

/// How close to the outline counts as "on the edge"; less for small shapes,
/// which would otherwise be all edge.
qreal edgeReach(const QPainterPath &path, qreal tolerance) {
  const QRectF box = path.boundingRect();
  return qMin(tolerance, 0.25 * qMin(box.width(), box.height()));
}

/// True if @p shape surrounds other shapes.
bool isFrame(const QGraphicsItem *shape, const QList<QGraphicsItem *> &shapes) {
  const QPainterPath path = outline(shape);
  const QRectF box = path.boundingRect();
  for (const QGraphicsItem *other : shapes) {
    const QRectF inner = outline(other).boundingRect();
    if (other != shape && inner.width() < box.width() &&
        inner.height() < box.height() && path.contains(inner.center()))
      return true;
  }
  return false;
}

/// How one end of a connector hangs on a shape.
struct Grip {
  const QGraphicsItem *shape = nullptr;
  bool pinned =
      false;    ///< holds its own spot, not the edge facing the other end
  QPointF spot; ///< pinned: where, as fractions of the shape's box
};

/**
 * The shapes the two ends of @p line belong to. An arrow drawn inside one
 * shape is not tied to it, and neither is an end that is well inside a frame
 * around other shapes, or inside the frame that surrounds its other end.
 */
void endShapes(const QList<QGraphicsItem *> &shapes, const QLineF &line,
               qreal tolerance, QGraphicsItem *&first, QGraphicsItem *&second) {
  first = shapeAt(shapes, line.p1(), tolerance);
  second = shapeAt(shapes, line.p2(), tolerance);
  if (first && first == second) {
    first = second = nullptr;
    return;
  }
  const auto deep = [tolerance](const QGraphicsItem *shape,
                                const QPointF &point) {
    const QPainterPath path = outline(shape);
    return QLineF(point, nearestOnOutline(path, point)).length() >
           edgeReach(path, tolerance);
  };
  if (first && deep(first, line.p1()) &&
      (isFrame(first, shapes) ||
       (second && outline(first).contains(middle(second)))))
    first = nullptr;
  if (second && deep(second, line.p2()) &&
      (isFrame(second, shapes) ||
       (first && outline(second).contains(middle(first)))))
    second = nullptr;
}

/// The grip of an end that is being placed: near the edge of a shape it
/// stays where it was put, well inside it faces the other end.
Grip placedGrip(const QGraphicsItem *shape, const QPointF &point,
                qreal tolerance) {
  if (!shape)
    return {};
  const QPainterPath path = outline(shape);
  const QPointF edge = nearestOnOutline(path, point);
  if (QLineF(point, edge).length() <= edgeReach(path, tolerance))
    return {shape, true, spotOf(shape, edge)};
  return {shape, false, {}};
}

/// The grip of an end of an existing connector.
Grip foundGrip(const QGraphicsItem *shape, const QPointF &end,
               const QPointF &otherEnd, const QGraphicsItem *otherShape) {
  if (!shape)
    return {};
  const QPainterPath path = outline(shape);
  const auto facing = [&](const QPointF &towards) {
    return QLineF(end, borderPoint(path, towards)).length() < 2.0;
  };
  if (facing(otherEnd) || (otherShape && facing(middle(otherShape))))
    return {shape, false, {}};
  return {shape, true, spotOf(shape, end)};
}

/// @p line with the gripped ends put where their shapes have them.
QLineF routed(const QLineF &line, const Grip &from, const Grip &to) {
  const auto aim = [](const Grip &grip, const QPointF &free) {
    if (!grip.shape)
      return free;
    return grip.pinned ? pointAt(grip.shape, grip.spot) : middle(grip.shape);
  };
  const auto place = [&](const Grip &grip, const QPointF &free,
                         const Grip &other, const QPointF &otherFree) {
    if (!grip.shape)
      return free;
    if (grip.pinned)
      return pointAt(grip.shape, grip.spot);
    return borderPoint(outline(grip.shape), aim(other, otherFree));
  };
  const QLineF result(place(from, line.p1(), to, line.p2()),
                      place(to, line.p2(), from, line.p1()));
  return result.length() < 1.0 ? line : result;
}

void addOutline(QList<QPainterPath> *list, const Grip &grip) {
  if (list && grip.shape)
    list->append(outline(grip.shape));
}

} // namespace

namespace {
/// How far from a line its words may be. (Older versions left more room.)
constexpr qreal kLabelReach = 26;

/// Upward normal of the line, or rightward for an upright one.
QPointF upwards(const QLineF &line) {
  const qreal length = line.length();
  if (length < 1e-6)
    return QPointF(0, -1);
  QPointF n(line.dy() / length, -line.dx() / length);
  if (n.y() > 1e-9 || (qAbs(n.y()) <= 1e-9 && n.x() < 0))
    n = -n;
  return n;
}

bool crosses(const QLineF &line, const QRectF &box) {
  if (box.contains(line.p1()) || box.contains(line.p2()))
    return true;
  const QLineF diagonals[] = {{box.topLeft(), box.bottomRight()},
                              {box.topRight(), box.bottomLeft()}};
  for (const QLineF &diagonal : diagonals)
    if (line.intersects(diagonal, nullptr) == QLineF::BoundedIntersection)
      return true;
  return false;
}

/// How far the label's box reaches from its middle along @p direction.
qreal reachOf(const QGraphicsItem *label, const QPointF &direction) {
  const QRectF box = wordsRect(label);
  return (qAbs(direction.x()) * box.width() +
          qAbs(direction.y()) * box.height()) /
         2;
}
/// Where the middle of a line's text goes when the line becomes @p now: as
/// far along it, and the same distance clear of it, as before.
QPointF carried(const QGraphicsItem *label, const QLineF &before,
                const QPointF &centre, const QLineF &now) {
  if (before.length() < 1e-6 || now.length() < 1e-6)
    return centre + now.pointAt(0.5) - before.pointAt(0.5);
  const QPointF offset = centre - before.pointAt(0.5);
  const QPointF along((before.p2() - before.p1()) / before.length());
  const QPointF across = upwards(before);
  const qreal side = QPointF::dotProduct(offset, across) < 0 ? -1 : 1;
  const qreal gap =
      std::abs(QPointF::dotProduct(offset, across)) - reachOf(label, across);
  const qreal limit = qMax(20.0, now.length() * 0.25);
  const qreal slide = qBound(-limit, QPointF::dotProduct(offset, along), limit);
  const QPointF alongNow((now.p2() - now.p1()) / now.length());
  const QPointF acrossNow = upwards(now);
  return now.pointAt(0.5) + alongNow * slide +
         acrossNow * (side * (reachOf(label, acrossNow) + gap));
}
} // namespace

QRectF wordsRect(const QGraphicsItem *item) {
  if (const auto *text = dynamic_cast<const LatexTextItem *>(item))
    return text->mapRectToScene(text->visibleRect());
  return item->sceneBoundingRect();
}

QGraphicsItem *lineLabel(const Connector &connector,
                         const QList<QGraphicsItem *> &items) {
  if (!connector)
    return nullptr;
  const QLineF line = sceneLine(connector);
  const qreal length = line.length();
  if (length < 1e-6)
    return nullptr;
  const QPointF middleOfLine = lineMiddle(connector);
  const QPointF along((line.p2() - line.p1()) / length);
  const QPointF across = upwards(line);
  QGraphicsItem *best = nullptr;
  qreal bestDistance = std::numeric_limits<qreal>::max();
  for (QGraphicsItem *item : items) {
    // Only text written as a line's label: a heading that happens to sit
    // above a line stays independent of it.
    if (!item || !item->isVisible() ||
        !item->data(AppConstants::LineLabelDataKey).toBool())
      continue;
    const QPointF d = middle(item) - middleOfLine;
    if (qAbs(QPointF::dotProduct(d, across)) >
            reachOf(item, across) + kLabelReach ||
        qAbs(QPointF::dotProduct(d, along)) > qMax(20.0, length * 0.25))
      continue;
    const qreal distance = QLineF(QPointF(), d).length();
    if (distance < bestDistance) {
      best = item;
      bestDistance = distance;
    }
  }
  return best;
}

QGraphicsItem *labelFor(QGraphicsItem *item,
                        const QList<QGraphicsItem *> &items) {
  if (const Connector line = asConnector(item))
    return lineLabel(line, items);
  return isShape(item) ? labelOf(item, items) : nullptr;
}

void placeLineLabel(QGraphicsItem *label, const Connector &connector) {
  if (!label || !connector)
    return;
  const QPointF n = upwards(sceneLine(connector));
  const QPointF spot = lineMiddle(connector) + n * (reachOf(label, n) + 3);
  label->setPos(label->pos() + spot - middle(label));
}

void placeLineLabel(QGraphicsItem *label, const Connector &connector,
                    const QList<QGraphicsItem *> &items) {
  if (!label || !connector)
    return;
  QList<QRectF> boxes; // shapes and texts
  QList<QLineF> lines;
  for (QGraphicsItem *item : items) {
    if (!item || item == label || !item->isVisible())
      continue;
    if (const Connector other = asConnector(item)) {
      if (other.line != connector.line)
        lines.append(sceneLine(other));
    } else if (isShape(item))
      boxes.append(outline(item).boundingRect());
    else if (isLabel(item) &&
             item->data(AppConstants::LineLabelDataKey).toBool())
      boxes.append(wordsRect(item));
  }
  const QLineF line = sceneLine(connector);
  if (line.length() < 1e-6)
    return;
  const QPointF along((line.p2() - line.p1()) / line.length());
  const QPointF n = upwards(line);
  const qreal step = qMax(20.0, line.length() * 0.25) / 4;
  const QPointF from = label->pos() + lineMiddle(connector) - middle(label);
  QPointF best = label->pos();
  qreal least = std::numeric_limits<qreal>::max();
  for (const int side : {1, -1})
    for (const int slide : {0, 1, -1, 2, -2, 3, -3}) {
      label->setPos(from + along * (slide * step) +
                    n * (side * (reachOf(label, n) + 3)));
      const QRectF taken = wordsRect(label).adjusted(2, 2, -2, -2);
      qreal cost = qAbs(slide) + (side < 0 ? 1.5 : 0);
      for (const QRectF &box : std::as_const(boxes))
        cost += taken.intersects(box) ? 100 : 0;
      for (const QLineF &other : std::as_const(lines))
        cost += crosses(other, taken) ? 30 : 0;
      if (cost < least) {
        least = cost;
        best = label->pos();
      }
    }
  label->setPos(best);
}

qreal labelRoom(const QGraphicsItem *shape) {
  const qreal width = outline(shape).boundingRect().width();
  // Ellipses and diamonds are narrow away from their middle.
  const qreal usable = dynamic_cast<const QGraphicsRectItem *>(shape) ? 0.92
                       : dynamic_cast<const QGraphicsEllipseItem *>(shape)
                           ? 0.78
                           : 0.68;
  return qMax<qreal>(48, width * usable - 6);
}

bool isShape(const QGraphicsItem *item) {
  if (!item)
    return false;
  if (dynamic_cast<const QGraphicsRectItem *>(item) ||
      dynamic_cast<const QGraphicsEllipseItem *>(item) ||
      dynamic_cast<const ArchitectureElementItem *>(item))
    return true;
  const auto *polygon = dynamic_cast<const QGraphicsPolygonItem *>(item);
  // An arrow head is a polygon too, but a part of its arrow.
  return polygon && polygon->polygon().size() >= 3 &&
         !asConnector(polygon->parentItem());
}

bool isLabel(const QGraphicsItem *item) {
  return dynamic_cast<const LatexTextItem *>(item) ||
         dynamic_cast<const QGraphicsTextItem *>(item) ||
         dynamic_cast<const QGraphicsSimpleTextItem *>(item);
}

QPainterPath outline(const QGraphicsItem *shape) {
  QPainterPath path;
  if (const auto *rect = dynamic_cast<const QGraphicsRectItem *>(shape)) {
    path = BoxItem::outlineOf(rect);
  } else if (const auto *ellipse =
                 dynamic_cast<const QGraphicsEllipseItem *>(shape)) {
    path.addEllipse(ellipse->rect());
  } else if (const auto *polygon =
                 dynamic_cast<const QGraphicsPolygonItem *>(shape)) {
    path.addPolygon(polygon->polygon());
    path.closeSubpath();
  } else if (shape) {
    path.addRect(shape->boundingRect());
  }
  return shape ? shape->sceneTransform().map(path) : path;
}

bool reaches(const QPainterPath &path, const QPointF &point, qreal tolerance) {
  if (path.contains(point))
    return true;
  QPainterPathStroker stroker;
  stroker.setWidth(2 * tolerance);
  return stroker.createStroke(path).contains(point);
}

QPointF borderPoint(const QPainterPath &path, const QPointF &towards) {
  QPointF inside = path.boundingRect().center();
  QPointF outside = towards;
  if (!path.contains(inside) || path.contains(outside))
    return towards;
  for (int i = 0; i < 32; ++i) {
    const QPointF half = (inside + outside) / 2.0;
    if (path.contains(half))
      inside = half;
    else
      outside = half;
  }
  return outside;
}

Connector asConnector(QGraphicsItem *item) {
  Connector connector;
  if (auto *line = dynamic_cast<QGraphicsLineItem *>(item)) {
    connector.line = line;
  } else if (auto *group = dynamic_cast<QGraphicsItemGroup *>(item)) {
    const QList<QGraphicsItem *> parts = group->childItems();
    if (parts.size() != 2)
      return connector;
    QGraphicsLineItem *line = nullptr;
    QGraphicsPolygonItem *head = nullptr;
    for (QGraphicsItem *part : parts) {
      if (auto *l = dynamic_cast<QGraphicsLineItem *>(part))
        line = l;
      else if (auto *p = dynamic_cast<QGraphicsPolygonItem *>(part))
        head = p;
    }
    // An arrow's head is a triangle whose tip is the end of its shaft.
    if (line && head && head->polygon().size() == 3 &&
        QLineF(head->mapToScene(head->polygon().at(0)),
               line->mapToScene(line->line().p2()))
                .length() < 1.0) {
      connector.line = line;
      connector.head = head;
    }
  }
  return connector;
}

QLineF sceneLine(const Connector &connector) {
  if (!connector)
    return {};
  const QLineF line = connector.line->line();
  return QLineF(connector.line->mapToScene(line.p1()),
                connector.line->mapToScene(line.p2()));
}

void setSceneLine(const Connector &connector, const QLineF &line) {
  if (!connector)
    return;
  auto *group =
      connector.head
          ? dynamic_cast<QGraphicsItemGroup *>(connector.line->parentItem())
          : nullptr;
  // A group only measures its parts when they join it, so take them out
  // while their geometry changes.
  if (group) {
    group->removeFromGroup(connector.line);
    group->removeFromGroup(connector.head);
  }
  connector.line->setLine(QLineF(connector.line->mapFromScene(line.p1()),
                                 connector.line->mapFromScene(line.p2())));
  if (QGraphicsPolygonItem *head = connector.head) {
    const qreal size =
        QLineF(head->polygon().at(0), head->polygon().at(1)).length();
    const QPointF tip = head->mapFromScene(line.p2());
    const QPointF tail = head->mapFromScene(line.p1());
    const double angle = std::atan2(tip.y() - tail.y(), tip.x() - tail.x());
    QPolygonF triangle;
    triangle << tip
             << tip - QPointF(std::cos(angle - M_PI / 6) * size,
                              std::sin(angle - M_PI / 6) * size)
             << tip - QPointF(std::cos(angle + M_PI / 6) * size,
                              std::sin(angle + M_PI / 6) * size);
    head->setPolygon(triangle);
  }
  if (group) {
    group->addToGroup(connector.line);
    group->addToGroup(connector.head);
  }
}

QLineF snapToShapes(const QLineF &line, const QList<QGraphicsItem *> &items,
                    qreal tolerance, QList<QPainterPath> *attachedTo) {
  QList<QGraphicsItem *> shapes;
  collectShapes(items, shapes);
  QGraphicsItem *first = nullptr;
  QGraphicsItem *second = nullptr;
  endShapes(shapes, line, tolerance, first, second);
  const Grip from = placedGrip(first, line.p1(), tolerance);
  const Grip to = placedGrip(second, line.p2(), tolerance);
  addOutline(attachedTo, from);
  addOutline(attachedTo, to);
  return routed(line, from, to);
}

QLineF moveEnd(const QLineF &before, bool tip, const QPointF &point,
               const QList<QGraphicsItem *> &items, qreal tolerance,
               bool attach, QList<QPainterPath> *attachedTo) {
  QList<QGraphicsItem *> shapes;
  collectShapes(items, shapes);
  QGraphicsItem *first = nullptr;
  QGraphicsItem *second = nullptr;
  endShapes(shapes, before, kReach, first, second);
  // The end that stays put keeps its hold; the dragged one finds a new one.
  Grip kept = tip ? foundGrip(first, before.p1(), before.p2(), second)
                  : foundGrip(second, before.p2(), before.p1(), first);
  const QLineF line =
      tip ? QLineF(before.p1(), point) : QLineF(point, before.p2());
  Grip moved;
  if (attach) {
    QGraphicsItem *newFirst = nullptr;
    QGraphicsItem *newSecond = nullptr;
    endShapes(shapes, line, tolerance, newFirst, newSecond);
    QGraphicsItem *shape = tip ? newSecond : newFirst;
    moved = placedGrip(shape, point, tolerance);
    // Dropped back into the shape the other end holds: a line within it.
    if (kept.shape && shapeAt(shapes, point, tolerance) == kept.shape) {
      moved = {};
      kept = {};
    }
  }
  addOutline(attachedTo, moved);
  return tip ? routed(line, kept, moved) : routed(line, moved, kept);
}

Ends endsOf(QGraphicsItem *item, const QList<QGraphicsItem *> &items) {
  Ends ends;
  if (const Connector connector = asConnector(item)) {
    QList<QGraphicsItem *> shapes;
    collectShapes(items, shapes);
    endShapes(shapes, sceneLine(connector), kReach, ends.from, ends.to);
  }
  return ends;
}

QGraphicsItem *labelOf(const QGraphicsItem *shape,
                       const QList<QGraphicsItem *> &items) {
  QList<QGraphicsItem *> shapes;
  collectShapes(items, shapes);
  const QRectF bounds = outline(shape).boundingRect();
  const QPointF centre = bounds.center();
  QGraphicsItem *best = nullptr;
  qreal bestDistance = std::numeric_limits<qreal>::max();
  for (QGraphicsItem *item : items) {
    if (!isLabel(item) || !item->isVisible() ||
        item->data(AppConstants::LineLabelDataKey).toBool())
      continue;
    const QPointF at = middle(item);
    // Text written off-centre is a note inside the shape, not its label.
    if (std::abs(at.x() - centre.x()) > bounds.width() * 0.2 ||
        std::abs(at.y() - centre.y()) > bounds.height() * 0.2 ||
        shapeAt(shapes, at, 0.0) != shape)
      continue;
    const qreal distance = QLineF(at, centre).length();
    if (distance < bestDistance) {
      best = item;
      bestDistance = distance;
    }
  }
  return best;
}

QPointF offsetFrom(const QGraphicsItem *label, const QGraphicsItem *shape) {
  if (!label || !shape)
    return {};
  return middle(label) - outline(shape).boundingRect().center();
}

void centreOn(QGraphicsItem *label, const QGraphicsItem *shape,
              const QPointF &offset) {
  if (!label || !shape)
    return;
  label->setPos(label->pos() + offset - offsetFrom(label, shape));
}

ItemRef refTo(QGraphicsItem *item, const ItemStore &store) {
  ItemRef ref;
  if (!item)
    return ref;
  while (QGraphicsItem *parent = item->parentItem()) {
    ref.childPath.prepend(parent->childItems().indexOf(item));
    item = parent;
  }
  ref.id = store.idForItem(item);
  return ref;
}

QGraphicsItem *resolve(const ItemRef &ref, const ItemStore &store) {
  QGraphicsItem *item = ref.isValid() ? store.item(ref.id) : nullptr;
  for (int index : ref.childPath) {
    if (!item)
      break;
    item = item->childItems().value(index);
  }
  return item;
}

Session::Session(const QList<QGraphicsItem *> &moving,
                 const QList<QGraphicsItem *> &all, ItemStore *store,
                 const std::function<bool(QGraphicsItem *)> &isLocked)
    : store_(store) {
  if (!store_)
    return;
  QList<QGraphicsItem *> shapes;
  collectShapes(all, shapes);
  QList<QGraphicsItem *> movingShapes;
  collectShapes(moving, movingShapes);
  const auto isLine = [](QGraphicsItem *item) {
    return static_cast<bool>(asConnector(item));
  };
  if (movingShapes.isEmpty() &&
      std::none_of(moving.cbegin(), moving.cend(), isLine))
    return;

  // A line's text goes where the line goes, unless it is moved itself.
  const auto takeLabel = [&](QGraphicsItem *item, const Connector &connector) {
    QGraphicsItem *label = lineLabel(connector, all);
    if (!label || moving.contains(label) || (isLocked && isLocked(label)))
      return;
    const ItemId labelId = store_->idForItem(label);
    const ItemRef ref = refTo(item, *store_);
    if (labelId.isValid() && ref.isValid())
      labels_.append({labelId, ref, label->pos(), lineMiddle(connector),
                      middle(label), 0, sceneLine(connector)});
  };
  for (QGraphicsItem *item : moving)
    if (const Connector connector = asConnector(item))
      takeLabel(item, connector);

  for (QGraphicsItem *item : all) {
    if (!item || moving.contains(item) || !item->isVisible())
      continue;
    const ItemId id = store_->idForItem(item);
    if (!id.isValid() || (isLocked && isLocked(item)))
      continue;
    if (const Connector connector = asConnector(item)) {
      const QLineF line = sceneLine(connector);
      QGraphicsItem *first = nullptr;
      QGraphicsItem *second = nullptr;
      endShapes(shapes, line, kReach, first, second);
      if (!movingShapes.contains(first) && !movingShapes.contains(second))
        continue;
      const Grip from = foundGrip(first, line.p1(), line.p2(), second);
      const Grip to = foundGrip(second, line.p2(), line.p1(), first);
      ends_.append({id, refTo(first, *store_), refTo(second, *store_), line,
                    first ? outline(first) : QPainterPath(),
                    second ? outline(second) : QPainterPath(), from.pinned,
                    to.pinned, from.spot, to.spot});
      takeLabel(item, connector);
    } else if (isLabel(item)) {
      QGraphicsItem *shape = shapeAt(shapes, middle(item), 0.0);
      if (!movingShapes.contains(shape))
        continue;
      const ItemRef ref = refTo(shape, *store_);
      const auto *latex = dynamic_cast<const LatexTextItem *>(item);
      if (ref.isValid())
        labels_.append({id, ref, item->pos(), middle(shape), middle(item),
                        latex ? latex->wrapWidth() : 0});
    }
  }
}

void Session::update() {
  for (const End &end : ends_) {
    const Connector connector = asConnector(store_->item(end.connector));
    if (!connector)
      continue;
    const QGraphicsItem *first = resolve(end.from, *store_);
    const QGraphicsItem *second = resolve(end.to, *store_);
    // Until a shape has actually changed, leave the arrow exactly as drawn.
    const bool unchanged = (!first || outline(first) == end.fromOutline) &&
                           (!second || outline(second) == end.toOutline);
    const QLineF line =
        unchanged ? end.before
                  : routed(end.before, {first, end.fromPinned, end.fromSpot},
                           {second, end.toPinned, end.toSpot});
    if (!sameLine(sceneLine(connector), line))
      setSceneLine(connector, line);
  }
  for (const Label &label : labels_) {
    QGraphicsItem *text = store_->item(label.label);
    QGraphicsItem *shape = resolve(label.shape, *store_);
    if (!text || !shape)
      continue;
    if (const Connector connector = asConnector(shape)) {
      const QLineF line = sceneLine(connector);
      if (sameLine(line, label.lineBefore))
        text->setPos(label.posBefore);
      else
        text->setPos(text->pos() +
                     carried(text, label.lineBefore, label.centreBefore, line) -
                     middle(text));
      continue;
    }
    const QPointF now = middle(shape);
    auto *latex = dynamic_cast<LatexTextItem *>(text);
    if (latex && label.wrapBefore > 0) {
      // Rewrapped for the shape's new width, about the same middle.
      latex->setWrapWidth(labelRoom(shape));
      text->setPos(text->pos() + label.centreBefore + now - label.shapeCentre -
                   middle(text));
    } else {
      text->setPos(label.posBefore + now - label.shapeCentre);
    }
  }
}

void Session::restore() {
  for (const End &end : ends_) {
    const Connector connector = asConnector(store_->item(end.connector));
    if (connector && !sameLine(sceneLine(connector), end.before))
      setSceneLine(connector, end.before);
  }
  for (const Label &label : labels_)
    if (auto *latex = dynamic_cast<LatexTextItem *>(store_->item(label.label));
        latex && label.wrapBefore > 0)
      latex->setWrapWidth(label.wrapBefore);
  for (const Label &label : labels_)
    if (QGraphicsItem *text = store_->item(label.label))
      text->setPos(label.posBefore);
}

std::unique_ptr<Action> Session::takeAction() {
  auto composite = std::make_unique<CompositeAction>();
  for (const End &end : ends_) {
    const Connector connector = asConnector(store_->item(end.connector));
    if (!connector)
      continue;
    const QLineF after = sceneLine(connector);
    if (sameLine(after, end.before))
      continue;
    const QPointer<ItemStore> store = store_;
    const ItemId id = end.connector;
    auto apply = [store, id](const QLineF &line) {
      if (store)
        setSceneLine(asConnector(store->item(id)), line);
    };
    const QLineF before = end.before;
    composite->addAction(std::make_unique<CallbackAction>(
        QStringLiteral("Move Arrow"), [apply, before]() { apply(before); },
        [apply, after]() { apply(after); }));
  }
  for (const Label &label : labels_) {
    QGraphicsItem *text = store_->item(label.label);
    if (auto *latex = dynamic_cast<LatexTextItem *>(text);
        latex && latex->wrapWidth() != label.wrapBefore) {
      const QPointer<ItemStore> store = store_;
      const ItemId id = label.label;
      auto apply = [store, id](qreal width) {
        if (auto *item = dynamic_cast<LatexTextItem *>(store ? store->item(id)
                                                             : nullptr))
          item->setWrapWidth(width);
      };
      const qreal before = label.wrapBefore;
      const qreal after = latex->wrapWidth();
      composite->addAction(std::make_unique<CallbackAction>(
          QStringLiteral("Wrap Text"), [apply, before]() { apply(before); },
          [apply, after]() { apply(after); }));
    }
    if (text && text->pos() != label.posBefore)
      composite->addAction(std::make_unique<MoveAction>(
          label.label, store_, label.posBefore, text->pos()));
  }
  if (composite->isEmpty())
    return nullptr;
  return composite;
}

} // namespace Attachments
