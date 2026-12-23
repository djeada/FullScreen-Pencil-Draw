/**
 * @file attachments.h
 * @brief Arrows and labels that stay with their shapes.
 *
 * Nothing is stored in the document: what hangs on a shape is read from the
 * geometry when the shape is about to move (an arrow end touching it, text
 * written inside it), so it works for loaded, pasted and older drawings too.
 */
#ifndef ATTACHMENTS_H
#define ATTACHMENTS_H

#include "../core/item_id.h"
#include <QGraphicsItemGroup>
#include <QGraphicsLineItem>
#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QStyle>
#include <QStyleOptionGraphicsItem>
#include <functional>
#include <memory>

class Action;
class ItemStore;
class QGraphicsItem;
class QGraphicsLineItem;
class QGraphicsPolygonItem;

namespace Attachments {

/// Shapes that carry labels and arrows: rectangles, ellipses, closed
/// polygons (diamonds) and architecture elements.
bool isShape(const QGraphicsItem *item);

/// Text objects (which can be a shape's label).
bool isLabel(const QGraphicsItem *item);

/// Closed outline of a shape in scene coordinates.
QPainterPath outline(const QGraphicsItem *shape);

/// True if @p point is inside the outline or within @p tolerance of it.
bool reaches(const QPainterPath &outline, const QPointF &point,
             qreal tolerance);

/// Where the line from the shape's middle towards @p towards leaves it.
QPointF borderPoint(const QPainterPath &outline, const QPointF &towards);

// A selected line or arrow is marked by handles on its two ends, so these
// draw none of Qt's dashed box around themselves.

class ArrowGroup : public QGraphicsItemGroup {
public:
  void paint(QPainter *, const QStyleOptionGraphicsItem *, QWidget *) override {
  }
};

class PlainLine : public QGraphicsLineItem {
public:
  using QGraphicsLineItem::QGraphicsLineItem;
  void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
             QWidget *widget) override {
    QStyleOptionGraphicsItem plain(*option);
    plain.state &= ~QStyle::State_Selected;
    QGraphicsLineItem::paint(painter, &plain, widget);
  }
};

/// A straight arrow or a plain line.
struct Connector {
  QGraphicsLineItem *line = nullptr;
  QGraphicsPolygonItem *head = nullptr; ///< null for a plain line
  explicit operator bool() const { return line; }
};
Connector asConnector(QGraphicsItem *item);
QLineF sceneLine(const Connector &connector);
void setSceneLine(const Connector &connector, const QLineF &line);

/// The shapes @p item (a line or arrow) starts and finishes on; null for an
/// end that is free.
struct Ends {
  QGraphicsItem *from = nullptr;
  QGraphicsItem *to = nullptr;
};
Ends endsOf(QGraphicsItem *item, const QList<QGraphicsItem *> &items);

/// The room the words of a text item really take up (its bounding box has a
/// margin, wider on one side); the bounding box of anything else.
QRectF wordsRect(const QGraphicsItem *item);

/// The label of @p item, be it a shape, a line or an arrow.
QGraphicsItem *labelFor(QGraphicsItem *item,
                        const QList<QGraphicsItem *> &items);

/// The text written beside the middle of a line or arrow, if any.
QGraphicsItem *lineLabel(const Connector &connector,
                         const QList<QGraphicsItem *> &items);
/// Put @p label just above the middle of the line.
void placeLineLabel(QGraphicsItem *label, const Connector &connector);
/// The same, but where it covers none of @p items if there is such a place:
/// a little further along the line, or on its other side.
void placeLineLabel(QGraphicsItem *label, const Connector &connector,
                    const QList<QGraphicsItem *> &items);
/// How wide text inside @p shape may run before it wraps.
qreal labelRoom(const QGraphicsItem *shape);

/**
 * Attach the ends of a new arrow to the shapes they start and finish on. An
 * end put near a shape's edge stays at that spot; one put well inside moves
 * out to the edge facing the other end, so an arrow drawn from one box into
 * another runs edge to edge. Ends inside one and the same shape are left
 * alone. The outlines attached to are added to @p attachedTo.
 */
QLineF snapToShapes(const QLineF &line, const QList<QGraphicsItem *> &items,
                    qreal tolerance, QList<QPainterPath> *attachedTo = nullptr);

/// A connector @p before with one end (the tip, or else the tail) dragged to
/// @p point. With @p attach it takes hold of a shape there.
QLineF moveEnd(const QLineF &before, bool tip, const QPointF &point,
               const QList<QGraphicsItem *> &items, qreal tolerance,
               bool attach, QList<QPainterPath> *attachedTo = nullptr);

/// The label written inside @p shape, or null.
QGraphicsItem *labelOf(const QGraphicsItem *shape,
                       const QList<QGraphicsItem *> &items);

/// Where the writing of @p label sits, relative to the middle of @p shape.
QPointF offsetFrom(const QGraphicsItem *label, const QGraphicsItem *shape);

/// Put the writing of @p label at @p offset from the middle of @p shape.
void centreOn(QGraphicsItem *label, const QGraphicsItem *shape,
              const QPointF &offset = QPointF());

/// An item that may be inside a group (which alone has an identity).
struct ItemRef {
  ItemId id;            ///< of the object on the canvas
  QList<int> childPath; ///< down to the item; empty for the object itself
  bool isValid() const { return id.isValid(); }
};
ItemRef refTo(QGraphicsItem *item, const ItemStore &store);
QGraphicsItem *resolve(const ItemRef &ref, const ItemStore &store);

/**
 * @brief What hangs on a set of shapes while they are moved or resized.
 *
 * Construct before the change, call update() whenever the shapes have moved,
 * then takeAction() for the undo step (or restore() to cancel).
 */
class Session {
public:
  /// @p moving are the objects about to change; @p all is the whole drawing.
  /// Arrows and labels for which @p isLocked answers true stay where they are.
  Session(const QList<QGraphicsItem *> &moving,
          const QList<QGraphicsItem *> &all, ItemStore *store,
          const std::function<bool(QGraphicsItem *)> &isLocked = {});

  bool isEmpty() const { return ends_.isEmpty() && labels_.isEmpty(); }
  void update();
  void restore();
  /// Undo step for what update() changed, or null if nothing did.
  std::unique_ptr<Action> takeAction();

private:
  struct End {
    ItemId connector;
    ItemRef from, to; ///< shape under each end; invalid if that end is free
    QLineF before;
    QPainterPath fromOutline, toOutline; ///< those shapes as they were
    bool fromPinned, toPinned;           ///< the end holds a spot of its own
    QPointF fromSpot, toSpot;            ///< that spot, within the shape
  };
  struct Label {
    ItemId label;
    ItemRef shape;
    QPointF posBefore;
    QPointF shapeCentre;
    QPointF centreBefore; ///< the text's own middle
    qreal wrapBefore = 0;
    QLineF lineBefore; ///< for a line's text
  };
  QList<End> ends_;
  QList<Label> labels_;
  ItemStore *store_;
};

} // namespace Attachments

#endif // ATTACHMENTS_H
