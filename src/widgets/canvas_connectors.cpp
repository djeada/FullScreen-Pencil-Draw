/**
 * @file canvas_connectors.cpp
 * @brief Canvas: dragging the ends of lines and arrows.
 */
#include "../core/action.h"
#include "../core/item_store.h"
#include "attachments.h"
#include "canvas.h"
#include "transform_handle_item.h"
#include <QPainter>
#include <QPointer>

namespace {

constexpr int kGripPixels = 9; ///< how close a press must be to an end
constexpr qreal kKnobPixels = 6.0;

} // namespace

qreal Canvas::attachTolerance() const {
  return qMax(12.0, 10.0 / currentZoom_);
}

QGraphicsItem *Canvas::soleConnector() const {
  if (!scene_ || currentShape_ != Selection)
    return nullptr;
  QGraphicsItem *only = nullptr;
  const QList<QGraphicsItem *> selected = scene_->selectedItems();
  for (QGraphicsItem *item : selected) {
    if (item->type() == TransformHandleItem::Type)
      continue;
    if (only)
      return nullptr;
    only = item;
  }
  if (!only || !Attachments::asConnector(only) || isItemLocked(only) ||
      !only->isVisible())
    return nullptr;
  return only;
}

std::optional<bool> Canvas::connectorEndAt(const QPoint &viewportPos) const {
  QGraphicsItem *item = soleConnector();
  if (!item)
    return std::nullopt;
  const QLineF line = Attachments::sceneLine(Attachments::asConnector(item));
  const auto distance = [&](const QPointF &end) {
    return QLineF(mapFromScene(end), viewportPos).length();
  };
  const qreal toTail = distance(line.p1());
  const qreal toTip = distance(line.p2());
  if (qMin(toTail, toTip) > kGripPixels)
    return std::nullopt;
  return toTip <= toTail;
}

bool Canvas::beginEndDrag(const QPoint &viewportPos) {
  const std::optional<bool> tip = connectorEndAt(viewportPos);
  ItemStore *store = itemStore();
  if (!tip || !store)
    return false;
  finishInlineEditing();
  QGraphicsItem *item = soleConnector();
  if (!item)
    return false;
  ItemId id = store->idForItem(item);
  if (!id.isValid())
    id = registerItem(item);
  if (!id.isValid())
    return false;
  const QLineF line = Attachments::sceneLine(Attachments::asConnector(item));
  const QPointF end = *tip ? line.p2() : line.p1();
  setDragMode(QGraphicsView::NoDrag);
  endDrag_ = EndDrag{id, *tip, line, end - mapToScene(viewportPos)};
  beginAttachments({item}); // its text goes along
  return true;
}

void Canvas::moveEndDrag(const QPointF &scenePos,
                         Qt::KeyboardModifiers modifiers) {
  ItemStore *store = itemStore();
  if (!endDrag_ || !store)
    return;
  const Attachments::Connector connector =
      Attachments::asConnector(store->item(endDrag_->connector));
  if (!connector)
    return;
  QPointF point = scenePos + endDrag_->grab;
  if (snapToGrid_)
    point = snapToGridPoint(point);
  const QPointF fixed =
      endDrag_->tip ? endDrag_->before.p1() : endDrag_->before.p2();
  if (modifiers & Qt::ShiftModifier)
    point = constrainedLineEnd(fixed, point);
  // Only arrows take hold of shapes; a plain line goes where it is put.
  const bool attach = connector.head && !(modifiers & Qt::ControlModifier);
  QList<QPainterPath> holds;
  const QLineF line =
      Attachments::moveEnd(endDrag_->before, endDrag_->tip, point,
                           documentItems(), attachTolerance(), attach, &holds);
  Attachments::setSceneLine(connector, line);
  updateAttachments();
  setAttachHints(holds);
  viewport()->update();
}

void Canvas::finishEndDrag() {
  if (!endDrag_)
    return;
  const EndDrag drag = *endDrag_;
  endDrag_.reset();
  setAttachHints({});
  setDragMode(QGraphicsView::RubberBandDrag);
  ItemStore *store = itemStore();
  const Attachments::Connector connector =
      Attachments::asConnector(store ? store->item(drag.connector) : nullptr);
  if (!connector)
    return;
  const QLineF after = Attachments::sceneLine(connector);
  if (QLineF(after.p1(), drag.before.p1()).length() < 0.01 &&
      QLineF(after.p2(), drag.before.p2()).length() < 0.01) {
    cancelAttachments();
    return;
  }
  const QPointer<ItemStore> guard = store;
  const ItemId id = drag.connector;
  auto apply = [guard, id](const QLineF &line) {
    if (guard)
      Attachments::setSceneLine(Attachments::asConnector(guard->item(id)),
                                line);
  };
  const QLineF before = drag.before;
  auto step = std::make_unique<CompositeAction>();
  step->addAction(std::make_unique<CallbackAction>(
      tr("Move Arrow End"), [apply, before]() { apply(before); },
      [apply, after]() { apply(after); }));
  finishAttachments(*step);
  addAction(std::move(step));
  viewport()->update();
  emit canvasModified();
}

void Canvas::cancelEndDrag() {
  if (!endDrag_)
    return;
  if (ItemStore *store = itemStore())
    Attachments::setSceneLine(
        Attachments::asConnector(store->item(endDrag_->connector)),
        endDrag_->before);
  cancelAttachments();
  endDrag_.reset();
  setDragMode(QGraphicsView::RubberBandDrag);
}

void Canvas::updateEndCursor(const QPoint &viewportPos) {
  const bool over = connectorEndAt(viewportPos).has_value();
  if (over)
    viewport()->setCursor(Qt::CrossCursor);
  else if (endCursorShown_)
    viewport()->unsetCursor();
  endCursorShown_ = over;
}

void Canvas::setAttachHints(const QList<QPainterPath> &outlines) {
  if (outlines == attachHints_)
    return;
  if (outlines.isEmpty())
    emit statusMessage(QString());
  if (attachHints_.isEmpty() && !outlines.isEmpty())
    emit statusMessage(tr("The arrow will stay attached to the highlighted "
                          "shape. Hold Ctrl to place its end freely."));
  attachHints_ = outlines;
  viewport()->update();
}

void Canvas::drawConnectorOverlay(QPainter *painter) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  const QColor accent(249, 115, 22);
  QPen outlinePen(accent, 3);
  outlinePen.setCosmetic(true);
  painter->setPen(outlinePen);
  painter->setBrush(Qt::NoBrush);
  for (const QPainterPath &path : attachHints_)
    painter->drawPath(path);

  if (QGraphicsItem *item = soleConnector()) {
    const QLineF line = Attachments::sceneLine(Attachments::asConnector(item));
    const qreal radius =
        kKnobPixels / qMax(0.01, qAbs(viewportTransform().m11()));
    QPen knobPen(QColor(0, 120, 215), 2);
    knobPen.setCosmetic(true);
    painter->setPen(knobPen);
    painter->setBrush(Qt::white);
    painter->drawEllipse(line.p1(), radius, radius);
    painter->drawEllipse(line.p2(), radius, radius);
  }
  painter->restore();
}
