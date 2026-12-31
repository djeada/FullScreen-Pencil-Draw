/**
 * @file layout_check.cpp
 */
#include "layout_check.h"
#include "../widgets/attachments.h"
#include "../widgets/brush_stroke_item.h"
#include "../widgets/electronics_elements.h"
#include "../widgets/latex_text_item.h"
#include "../widgets/mermaid_text_item.h"
#include "../widgets/text_on_path_item.h"
#include "../widgets/wire_item.h"
#include <QAbstractGraphicsShapeItem>
#include <QGraphicsItem>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QSet>
#include <QtMath>
#include <cmath>
#include <memory>

namespace LayoutCheck {
namespace {

/// How far inside its shape a label stays.
constexpr qreal kClearance = 4;
/// Touching by less than this is no fault.
constexpr qreal kSlack = 1.5;
constexpr int kMostReported = 12;

QList<QRectF> linesInScene(const LatexTextItem *text) {
  QList<QRectF> lines;
  for (const QRectF &line : text->lineRects())
    lines.append(text->mapRectToScene(line));
  return lines;
}

QPainterPath stroked(const QPainterPath &path, qreal width) {
  QPainterPathStroker stroker;
  stroker.setWidth(qMax<qreal>(1, width));
  return stroker.createStroke(path);
}

/// The ink of a line, an arrow or a freehand stroke; empty for anything else.
QPainterPath inkOfLine(QGraphicsItem *item) {
  if (const Attachments::Connector line = Attachments::asConnector(item)) {
    const QLineF ends = Attachments::sceneLine(line);
    QPainterPath path(ends.p1());
    path.lineTo(ends.p2());
    QPainterPath ink = stroked(path, line.line->pen().widthF());
    if (line.head)
      ink.addPolygon(line.head->mapToScene(line.head->polygon()));
    return ink;
  }
  if (const auto *curve = dynamic_cast<QGraphicsPathItem *>(item))
    return stroked(item->sceneTransform().map(curve->path()),
                   curve->pen().widthF());
  if (dynamic_cast<BrushStrokeItem *>(item) || dynamic_cast<WireItem *>(item) ||
      dynamic_cast<TextOnPathItem *>(item))
    return item->sceneTransform().map(item->shape());
  return {};
}

/// The area of a shape, picture or symbol; empty for anything else.
QPainterPath areaOf(QGraphicsItem *item) {
  if (const auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
    const bool noEdge =
        shape->pen().style() == Qt::NoPen || shape->pen().color().alpha() == 0;
    const bool noFill = shape->brush().style() == Qt::NoBrush ||
                        shape->brush().color().alpha() == 0;
    if (noEdge && noFill)
      return {}; // nobody sees it
  }
  if (Attachments::isShape(item))
    return Attachments::outline(item);
  QPainterPath path;
  if (dynamic_cast<QGraphicsPixmapItem *>(item) ||
      dynamic_cast<ElectronicsElementItem *>(item) ||
      dynamic_cast<MermaidTextItem *>(item))
    path.addRect(item->sceneBoundingRect());
  return path;
}

} // namespace

QStringList problems(const QList<QGraphicsItem *> &items,
                     const QList<QGraphicsItem *> &changed, const QRectF &page,
                     const std::function<QString(QGraphicsItem *)> &nameOf) {
  QSet<QGraphicsItem *> fresh(changed.begin(), changed.end());
  for (QGraphicsItem *item : changed)
    if (QGraphicsItem *label = Attachments::labelFor(item, items))
      fresh.insert(label);

  // Words are called by what they say, a label also by what it is on.
  const auto words = [&](LatexTextItem *text) {
    QString said = text->text().simplified();
    if (said.size() > 30)
      said = said.left(29) + QChar(0x2026);
    for (QGraphicsItem *owner : items)
      if (owner != text && Attachments::labelFor(owner, items) == text)
        return QStringLiteral("the label \"%1\" of %2")
            .arg(said, nameOf(owner));
    return QStringLiteral("\"%1\" (%2)").arg(said, nameOf(text));
  };

  QStringList found;
  const QRectF within = page.adjusted(-kSlack, -kSlack, kSlack, kSlack);
  for (int i = 0; i < items.size(); ++i) {
    QGraphicsItem *item = items.at(i);
    if (!item->isVisible())
      continue;
    auto *text = dynamic_cast<LatexTextItem *>(item);
    if (!text) {
      if (page.isEmpty() || !fresh.contains(item))
        continue;
      const QPainterPath area = areaOf(item), ink = inkOfLine(item);
      const QRectF extent =
          !area.isEmpty() ? area.boundingRect() : ink.boundingRect();
      if (!extent.isEmpty() && !within.contains(extent))
        found << QStringLiteral("%1 reaches off the page.").arg(nameOf(item));
      continue;
    }

    QList<QRectF> lines = linesInScene(text);
    QRectF all;
    for (QRectF &line : lines) {
      all |= line;
      line.adjust(kSlack, kSlack, -kSlack, -kSlack);
    }
    if (!page.isEmpty() && fresh.contains(text) && !within.contains(all))
      found << QStringLiteral("%1 reaches off the page.").arg(words(text));

    for (int j = 0; j < items.size(); ++j) {
      QGraphicsItem *other = items.at(j);
      if (other == item || !other->isVisible() ||
          (!fresh.contains(item) && !fresh.contains(other)))
        continue;
      const auto any = [&lines](const std::function<bool(const QRectF &)> &is) {
        return std::any_of(lines.cbegin(), lines.cend(), is);
      };
      if (auto *more = dynamic_cast<LatexTextItem *>(other)) {
        if (j < i)
          continue; // the pair was looked at from the other side
        const QList<QRectF> theirs = linesInScene(more);
        if (any([&theirs](const QRectF &mine) {
              return std::any_of(
                  theirs.cbegin(), theirs.cend(),
                  [&mine](const QRectF &t) { return mine.intersects(t); });
            }))
          found << QStringLiteral("%1 overlaps %2.")
                       .arg(words(text), words(more));
        continue;
      }
      if (const QPainterPath ink = inkOfLine(other); !ink.isEmpty()) {
        const Attachments::Connector line = Attachments::asConnector(other);
        if (any([&ink](const QRectF &r) { return ink.intersects(r); }) &&
            !(line && Attachments::lineLabel(line, items) == item))
          found << QStringLiteral("%1 is crossed by %2.")
                       .arg(words(text), nameOf(other));
        continue;
      }
      const QPainterPath area = areaOf(other);
      if (!area.isEmpty() && any([&area](const QRectF &r) {
            return area.intersects(r) && !area.contains(r);
          }))
        found << QStringLiteral("%1 crosses the edge of %2.")
                     .arg(words(text), nameOf(other));
    }
  }

  if (found.size() > kMostReported) {
    const int more = int(found.size()) - kMostReported;
    found = found.mid(0, kMostReported);
    found << QStringLiteral("And %1 more.").arg(more);
  }
  return found;
}

QRectF roomFor(const QString &type, const QRectF &box, LatexTextItem &words) {
  QRectF now = box.normalized();
  for (int attempt = 0; attempt < 80; ++attempt) {
    std::unique_ptr<QAbstractGraphicsShapeItem> shape;
    if (type == QLatin1String("ellipse"))
      shape = std::make_unique<QGraphicsEllipseItem>(now);
    else if (type == QLatin1String("diamond"))
      shape = std::make_unique<QGraphicsPolygonItem>(
          QPolygonF({QPointF(now.center().x(), now.top()),
                     QPointF(now.right(), now.center().y()),
                     QPointF(now.center().x(), now.bottom()),
                     QPointF(now.left(), now.center().y())}));
    else
      shape = std::make_unique<QGraphicsRectItem>(now);
    words.setWrapWidth(Attachments::labelRoom(shape.get()));
    Attachments::centreOn(&words, shape.get());

    const QPainterPath outline = Attachments::outline(shape.get());
    QRectF all;
    bool inside = true;
    for (const QRectF &line : linesInScene(&words)) {
      all |= line;
      inside = inside && outline.contains(line.adjusted(
                             -kClearance, -kClearance, kClearance, kClearance));
    }
    if (inside)
      return now;

    QSizeF size = now.size();
    if (type == QLatin1String("rectangle")) {
      // The words may sit a little off the middle, and the box grows about it.
      const QPointF mid = now.center();
      const QSizeF needed(
          2 * (qMax(mid.x() - all.left(), all.right() - mid.x()) + kClearance),
          2 * (qMax(mid.y() - all.top(), all.bottom() - mid.y()) + kClearance));
      size = size.expandedTo(needed);
      if (qCeil(size.width()) == qCeil(now.width()) &&
          qCeil(size.height()) == qCeil(now.height()))
        size.rheight() += 2;
    } else {
      size = (size * 1.08).expandedTo(size + QSizeF(4, 4));
    }
    // As much on each side, so that the middle stays exactly where it was.
    const qreal dx = std::ceil((size.width() - now.width()) / 2);
    const qreal dy = std::ceil((size.height() - now.height()) / 2);
    now.adjust(-dx, -dy, dx, dy);
  }
  return now;
}

} // namespace LayoutCheck
