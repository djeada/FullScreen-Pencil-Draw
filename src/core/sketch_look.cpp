/**
 * @file sketch_look.cpp
 */
#include "sketch_look.h"
#include "app_constants.h"
#include "box_item.h"
#include <QGraphicsEffect>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsPolygonItem>
#include <QPainter>
#include <QPen>
#include <QVector>
#include <algorithm>
#include <cmath>

namespace {

/// Random numbers that are the same on every computer.
class Dice {
public:
  explicit Dice(quint32 seed) : state_(seed ? seed : 1) {}
  /// From -1 to 1.
  qreal roll() {
    state_ ^= state_ << 13;
    state_ ^= state_ >> 17;
    state_ ^= state_ << 5;
    return state_ / 2147483647.5 - 1.0;
  }

private:
  quint32 state_;
};

/// Values that change smoothly along a line, from -1 to 1.
class Drift {
public:
  Drift(qreal length, qreal wave, Dice &dice)
      : wave_(wave), knots_(int(length / wave) + 3) {
    for (qreal &knot : knots_)
      knot = dice.roll();
  }
  qreal at(qreal distance) const {
    const qreal place = qBound(0.0, distance / wave_, knots_.size() - 2.0);
    const int before = int(place);
    const qreal t = place - before, smooth = t * t * (3 - 2 * t);
    return knots_.at(before) * (1 - smooth) + knots_.at(before + 1) * smooth;
  }

private:
  qreal wave_;
  QVector<qreal> knots_;
};

qreal distance(const QPointF &a, const QPointF &b) {
  return std::hypot(b.x() - a.x(), b.y() - a.y());
}

/// @p line with more points, none far from the next.
QPolygonF divided(const QPolygonF &line) {
  constexpr qreal kStep = 5;
  QPolygonF result;
  for (int i = 0; i + 1 < line.size(); ++i) {
    const QPointF a = line.at(i), b = line.at(i + 1);
    const int parts = qMax(1, int(std::ceil(distance(a, b) / kStep)));
    for (int part = 0; part < parts; ++part)
      result << a + (b - a) * part / parts;
  }
  if (!line.isEmpty())
    result << line.last();
  return result;
}

/// Follow @p line as a hand does, up to @p amount beside it. @p firm ends
/// are hit exactly, as those of an arrow are.
QPolygonF byHand(const QPolygonF &line, qreal amount, bool firm, Dice &dice) {
  constexpr qreal kWave = 65, kSettle = 24;
  const qreal length = SketchLook::lengthOf(line);
  amount = qMin(amount, length * 0.03);
  const Drift across(length, kWave, dice), down(length, kWave, dice);
  // Long lines bend a little as a whole.
  const qreal bend = dice.roll() * qMin(length * 0.006, 2 * amount);
  QPolygonF result = divided(line);
  const QPointF way = result.last() - result.first();
  const QPointF aside =
      length > 0 ? QPointF(-way.y(), way.x()) / length : QPointF();
  qreal gone = 0;
  QPointF previous = result.first();
  for (QPointF &point : result) {
    gone += distance(previous, point);
    previous = point;
    const qreal hold =
        firm ? qMin(1.0, qMin(gone, length - gone) / kSettle) : 1.0;
    point += QPointF(across.at(gone), down.at(gone)) * amount * hold +
             aside * bend * std::sin(M_PI * gone / qMax(1.0, length));
  }
  return result;
}

/// A closed line, begun at its upper left and drawn a little past its
/// beginning.
QPolygonF loopByHand(QPolygonF loop, qreal amount, Dice &dice) {
  if (loop.size() > 1 && loop.isClosed())
    loop.removeLast();
  loop = divided(loop << loop.first());
  loop.removeLast();
  const QRectF bounds = loop.boundingRect();
  const QPointF begin(bounds.left() +
                          bounds.width() * (0.3 + 0.08 * dice.roll()),
                      bounds.top());
  const auto nearest =
      std::min_element(loop.begin(), loop.end(), [&](QPointF a, QPointF b) {
        return distance(a, begin) < distance(b, begin);
      });
  std::rotate(loop.begin(), nearest, loop.end());
  const QPolygonF once = loop;
  loop << once.first();
  const qreal length = SketchLook::lengthOf(loop);
  const QPolygonF again =
      SketchLook::beginningOf(once, qMin(length * 0.07, 22 + 8 * dice.roll()));
  for (int i = 1; i < again.size(); ++i)
    loop << again.at(i);
  return byHand(loop, qMin(amount, length * 0.008), false, dice);
}

/// Lines a pencil would shade @p area with, along @p angle (in degrees).
QList<QPolygonF> shade(const QPolygonF &area, qreal angle, qreal gap,
                       Dice &dice) {
  QTransform turn;
  turn.rotate(-angle + 2 * dice.roll());
  const QTransform back = turn.inverted();
  const QPolygonF turned = turn.map(area);
  const QRectF bounds = turned.boundingRect();
  QList<QPolygonF> lines;
  bool forth = true;
  for (qreal y = bounds.top() + gap * 0.6; y < bounds.bottom();
       y += gap * (1 + 0.18 * dice.roll())) {
    QVector<qreal> crossings;
    for (int i = 0; i < turned.size(); ++i) {
      const QPointF a = turned.at(i), b = turned.at((i + 1) % turned.size());
      if ((a.y() <= y) != (b.y() <= y))
        crossings << a.x() + (y - a.y()) / (b.y() - a.y()) * (b.x() - a.x());
    }
    std::sort(crossings.begin(), crossings.end());
    for (int i = 0; i + 1 < crossings.size(); i += 2) {
      const qreal margin = gap * 0.35;
      qreal from = crossings.at(i) + margin * (1 + 0.8 * dice.roll()),
            to = crossings.at(i + 1) - margin * (1 + 0.8 * dice.roll());
      if (to - from < gap * 0.4)
        continue;
      QPolygonF line({QPointF(from, y + 0.08 * gap * dice.roll()),
                      QPointF((from + to) / 2, y + 0.16 * gap * dice.roll()),
                      QPointF(to, y + 0.08 * gap * dice.roll())});
      // Back and forth, as one shades
      if (!forth)
        std::reverse(line.begin(), line.end());
      forth = !forth;
      lines << back.map(line);
    }
  }
  return lines;
}

/// The angles of the lines a brush pattern stands for.
QVector<qreal> hatchingOf(Qt::BrushStyle style) {
  switch (style) {
  case Qt::HorPattern:
    return {0};
  case Qt::VerPattern:
    return {90};
  case Qt::CrossPattern:
    return {0, 90};
  case Qt::BDiagPattern:
    return {-45};
  case Qt::FDiagPattern:
    return {45};
  case Qt::DiagCrossPattern:
    return {-45, 45};
  default:
    return {};
  }
}

/// An arrow's head is a triangle beside its shaft, its first corner the tip.
bool isArrowHead(const QGraphicsPolygonItem *item) {
  if (item->polygon().size() != 3 || !item->parentItem())
    return false;
  const QList<QGraphicsItem *> parts = item->parentItem()->childItems();
  return std::any_of(parts.begin(), parts.end(), [](QGraphicsItem *part) {
    return dynamic_cast<QGraphicsLineItem *>(part);
  });
}

QPolygonF outlineOf(const QPainterPath &path) {
  // Finer than pixels: it may be shown enlarged.
  const QTransform fine = QTransform::fromScale(4, 4);
  return fine.inverted().map(path.toFillPolygon(fine));
}

/// A stroke whose width changes a little, as that of a pencil does.
void paintStroke(QPainter *painter, const QPolygonF &line, const QPen &pen,
                 quint32 seed) {
  if (line.size() < 2)
    return;
  if (seed == 0 || pen.style() != Qt::SolidLine) {
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPolyline(line);
    return;
  }
  Dice dice(seed);
  const qreal length = SketchLook::lengthOf(line);
  const Drift pressure(4000, 80, dice);
  QPolygonF left, right;
  QPointF firstWay, lastWay; // half as long as the stroke is wide there
  qreal gone = 0;
  for (int i = 0; i < line.size(); ++i) {
    const QPointF along =
        line.at(qMin(i + 1, int(line.size()) - 1)) - line.at(qMax(0, i - 1));
    const qreal size = std::hypot(along.x(), along.y());
    if (i > 0)
      gone += distance(line.at(i - 1), line.at(i));
    if (size <= 0)
      continue;
    const qreal lift = qMin(1.0, 0.6 + qMin(gone, length - gone) / 30);
    const qreal half = pen.widthF() / 2 * lift *
                       (1 + 0.14 * pressure.at(std::fmod(gone, 3800)));
    const QPointF aside = QPointF(-along.y(), along.x()) / size * half;
    left << line.at(i) + aside;
    right << line.at(i) - aside;
    lastWay = along / size * half;
    if (left.size() == 1)
      firstWay = lastWay;
  }
  if (left.isEmpty())
    return;
  // One outline: along one side, round the end, back and round the beginning
  const auto roundEnd = [](const QPointF &from, const QPointF &to,
                           const QPointF &way) {
    const QPointF middle = (from + to) / 2, aside = (from - to) / 2;
    QPolygonF arc;
    for (int i = 1; i < 6; ++i)
      arc << middle + aside * std::cos(M_PI * i / 6) +
                 way * std::sin(M_PI * i / 6);
    return arc;
  };
  QPolygonF ribbon = left;
  ribbon << roundEnd(left.last(), right.last(), lastWay);
  for (int i = int(right.size()) - 1; i >= 0; --i)
    ribbon << right.at(i);
  ribbon << roundEnd(right.first(), left.first(), -firstWay);
  painter->setPen(Qt::NoPen);
  painter->setBrush(pen.color());
  painter->drawPolygon(ribbon, Qt::WindingFill);
}

/// Paints its item by hand where a scene would have painted it.
class HandEffect : public QGraphicsEffect {
public:
  explicit HandEffect(const QGraphicsItem *item) : item_(item) {}
  QRectF boundingRectFor(const QRectF &rect) const override {
    return rect.adjusted(-10, -10, 10, 10);
  }

protected:
  void draw(QPainter *painter) override {
    painter->save();
    SketchLook::paint(painter, item_);
    if (item_->isSelected())
      SketchLook::paintSelection(painter, item_);
    painter->restore();
  }

private:
  const QGraphicsItem *item_; ///< owns this
};

} // namespace

namespace SketchLook {

qreal lengthOf(const QPolygonF &line) {
  qreal length = 0;
  for (int i = 0; i + 1 < line.size(); ++i)
    length += distance(line.at(i), line.at(i + 1));
  return length;
}

QPolygonF beginningOf(const QPolygonF &line, qreal length) {
  QPolygonF result;
  if (line.isEmpty() || length <= 0)
    return result;
  result << line.first();
  for (int i = 0; i + 1 < line.size(); ++i) {
    const qreal step = distance(line.at(i), line.at(i + 1));
    if (step >= length) {
      result << line.at(i) +
                    (line.at(i + 1) - line.at(i)) * length / qMax(step, 1e-9);
      break;
    }
    result << line.at(i + 1);
    length -= step;
  }
  return result;
}

qreal Strokes::length() const {
  qreal sum = 0;
  for (const QPolygonF &line : outline)
    sum += lengthOf(line);
  for (const QPolygonF &line : shading)
    sum += lengthOf(line);
  return sum;
}

bool suits(const QGraphicsItem *item) {
  if (const auto *ellipse = dynamic_cast<const QGraphicsEllipseItem *>(item))
    return ellipse->spanAngle() % 5760 == 0;
  return dynamic_cast<const QGraphicsRectItem *>(item) ||
         dynamic_cast<const QGraphicsPolygonItem *>(item) ||
         dynamic_cast<const QGraphicsLineItem *>(item);
}

quint32 seedOf(const QGraphicsItem *item) {
  return item ? item->data(AppConstants::SketchDataKey).toUInt() : 0;
}

void set(QGraphicsItem *item, quint32 seed) {
  if (!suits(item) || seedOf(item) == seed)
    return;
  item->setData(AppConstants::SketchDataKey,
                seed ? QVariant(seed) : QVariant());
  item->setGraphicsEffect(seed ? new HandEffect(item) : nullptr);
}

quint32 seedFor(const QGraphicsItem *item) {
  const QRectF place = item->sceneBoundingRect();
  quint32 seed = 2166136261u;
  for (const qreal value :
       {place.x(), place.y(), place.width(), place.height()}) {
    seed ^= quint32(qRound64(value * 4));
    seed *= 16777619u;
    seed ^= seed >> 13;
  }
  return seed ? seed : 1;
}

Strokes strokesOf(const QGraphicsItem *item) {
  Strokes strokes;
  const quint32 seed = seedOf(item);
  Dice dice(seed);
  if (const auto *line = dynamic_cast<const QGraphicsLineItem *>(item)) {
    const QPolygonF exact({line->line().p1(), line->line().p2()});
    strokes.outline << (seed ? byHand(exact, 0.9 + line->pen().widthF() * 0.3,
                                      true, dice)
                             : exact);
    return strokes;
  }

  const auto *shape = dynamic_cast<const QAbstractGraphicsShapeItem *>(item);
  if (!shape)
    return strokes;
  const auto *polygon = dynamic_cast<const QGraphicsPolygonItem *>(item);
  QPolygonF exact;
  bool corners = false; // drawn side by side
  if (const auto *rect = dynamic_cast<const QGraphicsRectItem *>(item)) {
    corners = BoxItem::radiusOf(rect) <= 0;
    exact = outlineOf(BoxItem::outlineOf(rect));
  } else if (const auto *ellipse =
                 dynamic_cast<const QGraphicsEllipseItem *>(item)) {
    QPainterPath path;
    path.addEllipse(ellipse->rect());
    exact = outlineOf(path);
  } else if (polygon) {
    exact = polygon->polygon();
    corners = exact.size() <= 9;
    if (seed && isArrowHead(polygon)) {
      // Two strokes that meet in the tip
      const QPointF tip = exact.at(0);
      strokes.outline << byHand({tip + (exact.at(1) - tip) * 1.25, tip,
                                 tip + (exact.at(2) - tip) * 1.25},
                                shape->pen().widthF() * 0.25, false, dice);
      return strokes;
    }
  }
  if (exact.size() < 3)
    return strokes;
  if (!exact.isClosed())
    exact << exact.first();
  const bool filled = shape->brush().style() != Qt::NoBrush;
  if (!seed) {
    strokes.outline << exact;
    if (filled)
      strokes.area = exact;
    return strokes;
  }

  const qreal width =
      shape->pen().style() == Qt::NoPen ? 2 : shape->pen().widthF();
  const qreal amount = 0.9 + width * 0.3;
  if (corners) {
    for (int i = 0; i + 1 < exact.size(); ++i) {
      const QPointF a = exact.at(i), b = exact.at(i + 1);
      const qreal side = distance(a, b);
      if (side <= 0)
        continue;
      // Sides cross a little at the corners.
      const auto over = [&]() {
        return (b - a) / side *
               qMin(side * 0.05, amount * (0.7 + 0.8 * qAbs(dice.roll())));
      };
      const QPointF before = over(), after = over();
      strokes.outline << byHand({a - before, b + after}, amount, false, dice);
    }
  } else {
    strokes.outline << loopByHand(exact, amount, dice);
  }
  if (filled) {
    const QVector<qreal> angles = hatchingOf(shape->brush().style());
    for (const qreal angle : angles)
      strokes.shading << shade(exact, angle, qMax(6.0, width * 2.9), dice);
    if (angles.isEmpty())
      strokes.area = exact;
  }
  return strokes;
}

void paint(QPainter *painter, const QGraphicsItem *item, qreal done) {
  const quint32 seed = seedOf(item);
  const Strokes strokes = strokesOf(item);
  const auto *line = dynamic_cast<const QGraphicsLineItem *>(item);
  const auto *shape = dynamic_cast<const QAbstractGraphicsShapeItem *>(item);
  if (!line && !shape)
    return;
  const QPen pen = line ? line->pen() : shape->pen();
  painter->setRenderHint(QPainter::Antialiasing);

  // The outline comes first in time but lies on top.
  qreal forOutline = 0;
  for (const QPolygonF &one : strokes.outline)
    forOutline += lengthOf(one);
  const qreal whole = strokes.length();
  const bool all = done >= 1;
  qreal left = whole * done;

  if (!strokes.area.isEmpty()) {
    painter->save();
    painter->setOpacity(painter->opacity() *
                        (all ? 1.0 : qBound(0.0, (done - 0.4) / 0.6, 1.0)));
    painter->setPen(Qt::NoPen);
    painter->setBrush(shape->brush());
    painter->drawPolygon(strokes.area);
    painter->restore();
  }
  if (!strokes.shading.isEmpty()) {
    qreal forShading = left - forOutline;
    painter->setBrush(Qt::NoBrush);
    painter->setPen(
        QPen(shape->brush().color(),
             pen.style() == Qt::NoPen ? 2.0 : qMax(1.0, pen.widthF() * 0.7),
             Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    for (const QPolygonF &one : strokes.shading) {
      if (all) {
        painter->drawPolyline(one);
        continue;
      }
      if (forShading <= 0)
        break;
      painter->drawPolyline(beginningOf(one, forShading));
      forShading -= lengthOf(one);
    }
  }
  if (pen.style() == Qt::NoPen)
    return;
  quint32 number = seed;
  for (const QPolygonF &one : strokes.outline) {
    if (!all && left <= 0)
      break;
    paintStroke(painter, all ? one : beginningOf(one, left), pen, number);
    left -= lengthOf(one);
    if (seed)
      number = number * 31 + 7;
  }
}

void paintSelection(QPainter *painter, const QGraphicsItem *item) {
  // Lines and arrows show handles instead.
  if (dynamic_cast<const QGraphicsLineItem *>(item) || item->parentItem())
    return;
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(Qt::gray, 0, Qt::DashLine));
  painter->drawRect(item->boundingRect());
}

} // namespace SketchLook
