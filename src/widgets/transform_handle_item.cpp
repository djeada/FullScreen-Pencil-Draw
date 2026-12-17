/**
 * @file transform_handle_item.cpp
 * @brief Implementation of visual transform handles.
 *
 * Items are tracked by ItemId only - never by raw pointer.
 */
#include "transform_handle_item.h"
#include "../core/item_store.h"
#include "../core/scene_renderer.h"
#include "../core/transform_action.h"
#include "attachments.h"
#include "brush_stroke_item.h"
#include "latex_text_item.h"
#include "wire_item.h"
#include <QCursor>
#include <QGraphicsItemGroup>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>
#include <cmath>
#include <utility>

namespace {
qreal textScaleForHandle(HandleType handle, qreal scaleX, qreal scaleY) {
  switch (handle) {
  case HandleType::MiddleLeft:
  case HandleType::MiddleRight:
    return scaleX;
  case HandleType::TopCenter:
  case HandleType::BottomCenter:
    return scaleY;
  case HandleType::TopLeft:
  case HandleType::TopRight:
  case HandleType::BottomLeft:
  case HandleType::BottomRight:
    return (scaleX + scaleY) / 2.0;
  default:
    return 1.0;
  }
}

qreal effectivePointSize(const QFont &font) {
  qreal size = font.pointSizeF();
  if (size <= 0.0) {
    size = static_cast<qreal>(font.pointSize());
  }
  return (size > 0.0) ? size : 14.0;
}

bool isCornerHandle(HandleType handle) {
  return handle == HandleType::TopLeft || handle == HandleType::TopRight ||
         handle == HandleType::BottomLeft || handle == HandleType::BottomRight;
}

// Geometry that still looks right when stretched: shapes, lines, strokes and
// arrows. Pictures, writing and diagram symbols do not.
bool canStretch(const QGraphicsItem *item) {
  if (dynamic_cast<const QAbstractGraphicsShapeItem *>(item) ||
      dynamic_cast<const QGraphicsLineItem *>(item) ||
      dynamic_cast<const BrushStrokeItem *>(item))
    return true;
  if (!dynamic_cast<const QGraphicsItemGroup *>(item))
    return false;
  const QList<QGraphicsItem *> children = item->childItems();
  for (const QGraphicsItem *child : children) {
    if (!canStretch(child))
      return false;
  }
  return !children.isEmpty();
}

QPointF cornerOf(const QRectF &r, HandleType handle) {
  switch (handle) {
  case HandleType::TopLeft:
    return r.topLeft();
  case HandleType::TopRight:
    return r.topRight();
  case HandleType::BottomLeft:
    return r.bottomLeft();
  default:
    return r.bottomRight();
  }
}
} // namespace

TransformHandleItem::TransformHandleItem(const ItemId &targetId,
                                         ItemStore *store,
                                         SceneRenderer *renderer,
                                         QGraphicsItem *parent)
    : QGraphicsObject(parent), targetItemId_(targetId), itemStore_(store),
      renderer_(renderer), sceneEventFilterInstalled_(false),
      isTransforming_(false), activeHandle_(HandleType::None),
      wasMovable_(false), wasSelectable_(false), cachedTargetBounds_(),
      previousTargetBounds_() {
  ofSelection_ = !targetId.isValid();
  setAcceptHoverEvents(true);
  setFlag(QGraphicsItem::ItemIsSelectable, false);
  setFlag(QGraphicsItem::ItemIsMovable, false);
  // High Z value so handles appear above everything
  setZValue(1e9 + 1);
  ensureSceneEventFilter();
  updateHandles();
}

QGraphicsItem *TransformHandleItem::targetItem() const {
  if (!itemStore_ || !targetItemId_.isValid())
    return nullptr;
  return itemStore_->item(targetItemId_);
}

QGraphicsItem *TransformHandleItem::resolveTargetItem() const {
  if (!itemStore_ || !targetItemId_.isValid())
    return nullptr;
  return itemStore_->item(targetItemId_);
}

TransformHandleItem::~TransformHandleItem() {
  QGraphicsItem *target = resolveTargetItem();
  if (target) {
    // Restore flags that may have been temporarily disabled during a transform.
    if (isTransforming_) {
      target->setFlag(QGraphicsItem::ItemIsMovable, wasMovable_);
    }
    if (sceneEventFilterInstalled_) {
      target->removeSceneEventFilter(this);
    }
  }
}

void TransformHandleItem::clearTargetItem() {
  QGraphicsItem *target = resolveTargetItem();
  if (target) {
    // Restore flags that may have been temporarily disabled during a transform.
    if (isTransforming_) {
      target->setFlag(QGraphicsItem::ItemIsMovable, wasMovable_);
      isTransforming_ = false;
      activeHandle_ = HandleType::None;
    }
    if (sceneEventFilterInstalled_) {
      target->removeSceneEventFilter(this);
      sceneEventFilterInstalled_ = false;
    }
  }
  targetItemId_ = ItemId();
}

QVariant TransformHandleItem::itemChange(GraphicsItemChange change,
                                         const QVariant &value) {
  if (change == QGraphicsItem::ItemSceneHasChanged) {
    ensureSceneEventFilter();
  }
  return QGraphicsObject::itemChange(change, value);
}

QRectF TransformHandleItem::boundingRect() const {
  QRectF bounds = cachedTargetBounds_;
  if (bounds.isEmpty()) {
    bounds = targetBoundsInScene();
  }
  if (bounds.isEmpty())
    return QRectF();

  // Helper to expand bounds to include handles and rotation handle
  auto expandForHandles = [this](const QRectF &rect) {
    const qreal m = effectiveHandleSize();
    const qreal topExtra =
        m + effectiveRotationOffset() + effectiveRotationRadius();
    return rect.adjusted(-m, -topExtra, m, m);
  };

  QRectF expandedBounds = expandForHandles(bounds);

  // If we have previous bounds that differ from current, include them in the
  // bounding rect to ensure the old anchor positions get repainted (cleared).
  // This prevents the visual trail artifact when items are dragged.
  // Note: previousTargetBounds_ is set in updateHandles() before
  // prepareGeometryChange().
  if (!previousTargetBounds_.isEmpty() && previousTargetBounds_ != bounds) {
    QRectF oldExpandedBounds = expandForHandles(previousTargetBounds_);
    return expandedBounds.united(oldExpandedBounds);
  }

  return expandedBounds;
}

QPainterPath TransformHandleItem::shape() const {
  QPainterPath path;

  QRectF bounds = cachedTargetBounds_;
  if (bounds.isEmpty()) {
    bounds = targetBoundsInScene();
  }
  if (bounds.isEmpty())
    return path;

  // Add all handle rects to shape for hit testing
  for (int i = static_cast<int>(HandleType::TopLeft);
       i <= static_cast<int>(HandleType::BottomRight); ++i) {
    HandleType type = static_cast<HandleType>(i);
    path.addRect(handleRect(type));
  }

  // Add rotation handle
  path.addEllipse(rotationHandleCenter(bounds),
                  effectiveRotationRadius() + 2 / viewScale(),
                  effectiveRotationRadius() + 2 / viewScale());

  return path;
}

QRectF TransformHandleItem::targetBoundsInScene() const {
  if (ofSelection_) {
    QRectF all;
    if (!scene())
      return all;
    const QList<QGraphicsItem *> selected = scene()->selectedItems();
    for (const QGraphicsItem *item : selected)
      if (!item->parentItem() && item->type() != Type &&
          item->type() != WireItem::Type)
        all |= item->sceneBoundingRect();
    return all;
  }
  QGraphicsItem *target = resolveTargetItem();
  if (!target)
    return QRectF();
  return target->mapToScene(target->boundingRect()).boundingRect();
}

qreal TransformHandleItem::viewScale() const {
  if (!scene())
    return 1.0;
  const QList<QGraphicsView *> views = scene()->views();
  for (QGraphicsView *view : views) {
    if (view && view->isVisible()) {
      // The view's zoom, however it is turned.
      const qreal s =
          std::hypot(view->transform().m11(), view->transform().m12());
      if (s > 0.0001)
        return s;
    }
  }
  return 1.0;
}

QPointF TransformHandleItem::rotationHandleCenter(const QRectF &bounds) const {
  return QPointF(bounds.center().x(), bounds.top() - effectiveRotationOffset());
}

void TransformHandleItem::ensureSceneEventFilter() {
  QGraphicsItem *target = resolveTargetItem();
  if (!target || sceneEventFilterInstalled_)
    return;
  if (scene() && target->scene() == scene()) {
    target->installSceneEventFilter(this);
    sceneEventFilterInstalled_ = true;
  }
}

void TransformHandleItem::paint(QPainter *painter,
                                const QStyleOptionGraphicsItem * /*option*/,
                                QWidget * /*widget*/) {
  painter->setRenderHint(QPainter::Antialiasing);

  QRectF bounds = cachedTargetBounds_;
  if (bounds.isEmpty()) {
    bounds = targetBoundsInScene();
  }
  if (bounds.isEmpty())
    return;

  // Draw selection rectangle with solid blue border (constant on-screen width)
  QPen borderPen(SELECTION_BORDER_COLOR, SELECTION_BORDER_WIDTH);
  borderPen.setCosmetic(true);
  borderPen.setStyle(Qt::SolidLine);
  painter->setPen(borderPen);
  painter->setBrush(Qt::NoBrush);
  painter->drawRect(bounds);

  // Draw resize handles
  QPen handlePen(HANDLE_BORDER_COLOR, 1.5);
  handlePen.setCosmetic(true);
  painter->setPen(handlePen);
  painter->setBrush(HANDLE_FILL_COLOR);

  // Draw all 8 resize handles
  for (int i = static_cast<int>(HandleType::TopLeft);
       i <= static_cast<int>(HandleType::BottomRight); ++i) {
    HandleType type = static_cast<HandleType>(i);
    QRectF rect = handleRect(type);
    painter->drawRect(rect);
  }

  // Draw rotation handle connection line
  QPointF topCenter(bounds.center().x(), bounds.top());
  QPointF rotationCenter = rotationHandleCenter(bounds);

  QPen linePen(SELECTION_BORDER_COLOR, 1.0);
  linePen.setCosmetic(true);
  linePen.setStyle(Qt::DashLine);
  painter->setPen(linePen);
  painter->drawLine(topCenter, rotationCenter);

  // Draw rotation handle (circle)
  const qreal rotR = effectiveRotationRadius();
  QPen rotPen(ROTATION_HANDLE_COLOR, 2.0);
  rotPen.setCosmetic(true);
  painter->setPen(rotPen);
  painter->setBrush(HANDLE_FILL_COLOR);
  painter->drawEllipse(rotationCenter, rotR, rotR);

  // Draw rotation arrow icon inside the handle
  QPen arrowPen(ROTATION_HANDLE_COLOR, 1.5);
  arrowPen.setCosmetic(true);
  painter->setPen(arrowPen);
  qreal arrowSize = rotR * 0.6;
  painter->drawArc(QRectF(rotationCenter.x() - arrowSize,
                          rotationCenter.y() - arrowSize, arrowSize * 2,
                          arrowSize * 2),
                   30 * 16, 120 * 16);
}

void TransformHandleItem::updateHandles() {
  QRectF newBounds = targetBoundsInScene();
  const qreal scale = viewScale();

  // Always sync previousTargetBounds_ so that boundingRect() "heals"
  // after one frame (previous == current → no union → minimal rect).
  previousTargetBounds_ = cachedTargetBounds_;

  if (newBounds == cachedTargetBounds_ &&
      qFuzzyCompare(scale, cachedViewScale_))
    return;

  // Notify the scene that geometry is about to change.
  // At this point, boundingRect() will return a union of old and new bounds
  // because previousTargetBounds_ holds the old position.
  prepareGeometryChange();

  // Update the cached bounds to the new position
  cachedTargetBounds_ = newBounds;
  cachedViewScale_ = scale;

  update();
}

HandleType TransformHandleItem::handleAtPoint(const QPointF &pos) const {
  QRectF bounds = cachedTargetBounds_;
  if (bounds.isEmpty()) {
    bounds = targetBoundsInScene();
  }
  if (bounds.isEmpty())
    return HandleType::None;

  // Check rotation handle first
  if (QLineF(pos, rotationHandleCenter(bounds)).length() <=
      effectiveRotationRadius() + 4 / viewScale())
    return HandleType::Rotate;

  // Check resize handles
  for (int i = static_cast<int>(HandleType::TopLeft);
       i <= static_cast<int>(HandleType::BottomRight); ++i) {
    HandleType type = static_cast<HandleType>(i);
    if (handleRect(type).contains(pos))
      return type;
  }

  return HandleType::None;
}

QRectF TransformHandleItem::handleRect(HandleType type) const {
  QRectF bounds = cachedTargetBounds_;
  if (bounds.isEmpty()) {
    bounds = targetBoundsInScene();
  }
  if (bounds.isEmpty())
    return QRectF();
  QPointF center;

  switch (type) {
  case HandleType::TopLeft:
    center = bounds.topLeft();
    break;
  case HandleType::TopCenter:
    center = QPointF(bounds.center().x(), bounds.top());
    break;
  case HandleType::TopRight:
    center = bounds.topRight();
    break;
  case HandleType::MiddleLeft:
    center = QPointF(bounds.left(), bounds.center().y());
    break;
  case HandleType::MiddleRight:
    center = QPointF(bounds.right(), bounds.center().y());
    break;
  case HandleType::BottomLeft:
    center = bounds.bottomLeft();
    break;
  case HandleType::BottomCenter:
    center = QPointF(bounds.center().x(), bounds.bottom());
    break;
  case HandleType::BottomRight:
    center = bounds.bottomRight();
    break;
  default:
    return QRectF();
  }

  const qreal half = effectiveHandleSize() / 2.0;
  return QRectF(center.x() - half, center.y() - half, effectiveHandleSize(),
                effectiveHandleSize());
}

QCursor TransformHandleItem::cursorForHandle(HandleType type) const {
  switch (type) {
  case HandleType::TopLeft:
  case HandleType::BottomRight:
    return Qt::SizeFDiagCursor;
  case HandleType::TopRight:
  case HandleType::BottomLeft:
    return Qt::SizeBDiagCursor;
  case HandleType::TopCenter:
  case HandleType::BottomCenter:
    return Qt::SizeVerCursor;
  case HandleType::MiddleLeft:
  case HandleType::MiddleRight:
    return Qt::SizeHorCursor;
  case HandleType::Rotate:
    return Qt::CrossCursor;
  default:
    return Qt::ArrowCursor;
  }
}

void TransformHandleItem::hoverMoveEvent(QGraphicsSceneHoverEvent *event) {
  HandleType handle = handleAtPoint(event->scenePos());
  if (handle != HandleType::None) {
    setCursor(cursorForHandle(handle));
  } else {
    unsetCursor();
  }
  QString hint;
  if (handle == HandleType::Rotate)
    hint = tr("Drag to rotate (Shift: 15\u00b0 steps)");
  else if (isCornerHandle(handle))
    hint = keepsAspectByDefault() ? tr("Drag to resize (Shift: stretch freely)")
                                  : tr("Drag to resize (Shift: keep shape)");
  setToolTip(hint);
  QGraphicsObject::hoverMoveEvent(event);
}

bool TransformHandleItem::sceneEventFilter(QGraphicsItem *watched,
                                           QEvent *event) {
  QGraphicsItem *target = resolveTargetItem();
  if (watched == target) {
    // GraphicsSceneMove is only dispatched for QGraphicsWidget subclasses.
    // Regular items (rects, ellipses, paths, element items) only receive
    // GraphicsSceneMouseMove during drag and GraphicsSceneMouseRelease.
    // We must handle all three to keep handles in sync for all item types.
    QEvent::Type eventType = event->type();
    if (eventType == QEvent::GraphicsSceneMove ||
        eventType == QEvent::GraphicsSceneMouseMove ||
        eventType == QEvent::GraphicsSceneMouseRelease) {
      updateHandles();
    }
  }
  return QGraphicsObject::sceneEventFilter(watched, event);
}

void TransformHandleItem::hoverLeaveEvent(QGraphicsSceneHoverEvent *event) {
  unsetCursor();
  QGraphicsObject::hoverLeaveEvent(event);
}

void TransformHandleItem::mousePressEvent(QGraphicsSceneMouseEvent *event) {
  if (event->button() != Qt::LeftButton) {
    event->ignore();
    return;
  }

  activeHandle_ = handleAtPoint(event->scenePos());
  if (activeHandle_ == HandleType::None) {
    event->ignore();
    return;
  }

  event->accept();
  isTransforming_ = true;
  lastMousePos_ = event->scenePos();
  pressPos_ = event->scenePos();
  appliedRotation_ = 0.0;

  // Store original state for undo
  QGraphicsItem *target = resolveTargetItem();
  if (target) {
    originalTransform_ = target->transform();
    originalPos_ = target->pos();
    originalBounds_ = targetBoundsInScene();
    transformOrigin_ = originalBounds_.center();

    // Temporarily disable item's movable/selectable flags to prevent
    // interference
    wasMovable_ = target->flags() & QGraphicsItem::ItemIsMovable;
    wasSelectable_ = target->flags() & QGraphicsItem::ItemIsSelectable;
    target->setFlag(QGraphicsItem::ItemIsMovable, false);
  } else if (ofSelection_) {
    originalTransform_ = QTransform();
    originalBounds_ = targetBoundsInScene();
    transformOrigin_ = originalBounds_.center();
  }

  emit transformStarted();
}

void TransformHandleItem::mouseMoveEvent(QGraphicsSceneMouseEvent *event) {
  if (!isTransforming_ || activeHandle_ == HandleType::None) {
    event->ignore();
    return;
  }

  event->accept();

  bool applied = true;
  if (activeHandle_ == HandleType::Rotate) {
    applyRotation(event->scenePos(), event->modifiers());
  } else {
    applied = applyResize(event->scenePos(), event->modifiers());
  }

  // A rejected step (below the minimum size) keeps the reference point, so
  // the handle stays under the cursor instead of drifting away from it.
  if (applied)
    lastMousePos_ = event->scenePos();
  updateHandles();
}

void TransformHandleItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event) {
  if (!isTransforming_) {
    event->ignore();
    return;
  }
  // Only the button that started the transform ends it.
  if (event->button() != Qt::LeftButton) {
    event->ignore();
    return;
  }

  event->accept();

  // Restore the item's original flags
  QGraphicsItem *target = resolveTargetItem();
  if (target) {
    target->setFlag(QGraphicsItem::ItemIsMovable, wasMovable_);
  }

  isTransforming_ = false;
  activeHandle_ = HandleType::None;

  emit transformCompleted();
}

bool TransformHandleItem::keepsAspectByDefault() const {
  // The other selected items follow this resize, so they count too.
  QList<QGraphicsItem *> items =
      scene() ? scene()->selectedItems() : QList<QGraphicsItem *>();
  if (QGraphicsItem *target = resolveTargetItem())
    items.append(target);
  for (const QGraphicsItem *item : std::as_const(items)) {
    if (item->type() != WireItem::Type && !canStretch(item))
      return true;
  }
  return false;
}

bool TransformHandleItem::applyResize(const QPointF &mousePos,
                                      Qt::KeyboardModifiers modifiers) {
  QGraphicsItem *target = resolveTargetItem();
  if (!target && !ofSelection_)
    return false;

  // Always from the box as it was grabbed: text does not scale evenly, so
  // step-by-step scaling would depend on the path the mouse took.
  const QRectF currentBounds = originalBounds_;
  const QPointF delta = mousePos - pressPos_;

  // Calculate new bounds based on which handle is being dragged
  QRectF newBounds = currentBounds;

  switch (activeHandle_) {
  case HandleType::TopLeft:
    newBounds.setTopLeft(newBounds.topLeft() + delta);
    break;
  case HandleType::TopCenter:
    newBounds.setTop(newBounds.top() + delta.y());
    break;
  case HandleType::TopRight:
    newBounds.setTopRight(newBounds.topRight() + delta);
    break;
  case HandleType::MiddleLeft:
    newBounds.setLeft(newBounds.left() + delta.x());
    break;
  case HandleType::MiddleRight:
    newBounds.setRight(newBounds.right() + delta.x());
    break;
  case HandleType::BottomLeft:
    newBounds.setBottomLeft(newBounds.bottomLeft() + delta);
    break;
  case HandleType::BottomCenter:
    newBounds.setBottom(newBounds.bottom() + delta.y());
    break;
  case HandleType::BottomRight:
    newBounds.setBottomRight(newBounds.bottomRight() + delta);
    break;
  default:
    return false;
  }

  if (isCornerHandle(activeHandle_) && !originalBounds_.isEmpty() &&
      keepsAspectByDefault() != bool(modifiers & Qt::ShiftModifier)) {
    // One factor for both axes, measured along the diagonal from the size at
    // the press so that the corner stays near the cursor.
    const HandleType opposite =
        activeHandle_ == HandleType::TopLeft      ? HandleType::BottomRight
        : activeHandle_ == HandleType::TopRight   ? HandleType::BottomLeft
        : activeHandle_ == HandleType::BottomLeft ? HandleType::TopRight
                                                  : HandleType::TopLeft;
    const QPointF anchored = cornerOf(originalBounds_, opposite);
    const QPointF diagonal =
        cornerOf(originalBounds_, activeHandle_) - anchored;
    const QPointF wanted = diagonal + (mousePos - pressPos_);
    const qreal factor = QPointF::dotProduct(wanted, diagonal) /
                         QPointF::dotProduct(diagonal, diagonal);
    if (factor <= 0.0)
      return false;
    const QSizeF size = originalBounds_.size() * factor;
    const QPointF fixed = cornerOf(currentBounds, opposite);
    const qreal signX = diagonal.x() < 0 ? -1.0 : 1.0;
    const qreal signY = diagonal.y() < 0 ? -1.0 : 1.0;
    newBounds = QRectF(fixed, fixed + QPointF(signX * size.width(),
                                              signY * size.height()))
                    .normalized();
  }

  // Ensure a minimum size, but only along the axes this handle changes and
  // only for extents that were at least that big: a thin horizontal line
  // must still be resizable from its side handles.
  const qreal minSize = 10.0;
  const bool changesWidth = activeHandle_ != HandleType::TopCenter &&
                            activeHandle_ != HandleType::BottomCenter;
  const bool changesHeight = activeHandle_ != HandleType::MiddleLeft &&
                             activeHandle_ != HandleType::MiddleRight;
  if ((changesWidth && currentBounds.width() >= minSize &&
       newBounds.width() < minSize) ||
      (changesHeight && currentBounds.height() >= minSize &&
       newBounds.height() < minSize) ||
      newBounds.width() <= 0.0 || newBounds.height() <= 0.0)
    return false;

  // Calculate scale factors, guarding against degenerate source bounds
  // (e.g., a zero-length line) which would produce infinite scales.
  const qreal safeWidth = qMax<qreal>(currentBounds.width(), 0.0001);
  const qreal safeHeight = qMax<qreal>(currentBounds.height(), 0.0001);
  qreal scaleX = newBounds.width() / safeWidth;
  qreal scaleY = newBounds.height() / safeHeight;

  // Get the anchor point (opposite corner/edge) in scene coordinates
  QPointF anchor;
  switch (activeHandle_) {
  case HandleType::TopLeft:
    anchor = currentBounds.bottomRight();
    break;
  case HandleType::TopCenter:
    anchor = QPointF(currentBounds.center().x(), currentBounds.bottom());
    break;
  case HandleType::TopRight:
    anchor = currentBounds.bottomLeft();
    break;
  case HandleType::MiddleLeft:
    anchor = QPointF(currentBounds.right(), currentBounds.center().y());
    break;
  case HandleType::MiddleRight:
    anchor = QPointF(currentBounds.left(), currentBounds.center().y());
    break;
  case HandleType::BottomLeft:
    anchor = currentBounds.topRight();
    break;
  case HandleType::BottomCenter:
    anchor = QPointF(currentBounds.center().x(), currentBounds.top());
    break;
  case HandleType::BottomRight:
    anchor = currentBounds.topLeft();
    break;
  default:
    anchor = currentBounds.center();
    break;
  }

  emit resizeRestarted();

  // Handle text items specially - adjust font size instead of transform scaling
  if (LatexTextItem *textItem = dynamic_cast<LatexTextItem *>(target)) {
    // Use axis-aware scale so side handles feel as responsive as corner
    // handles.
    qreal uniformScale = textScaleForHandle(activeHandle_, scaleX, scaleY);
    QFont currentFont = textItem->font();
    qreal currentSize = effectivePointSize(currentFont);
    qreal newSize = qBound(8.0, currentSize * uniformScale, 256.0);
    if (qAbs(newSize - currentSize) > 0.01) {
      // Grow/shrink away from the opposite corner/edge, like other items.
      const QRectF local = textItem->boundingRect();
      const QPointF localAnchor = textItem->mapFromScene(anchor);
      if (local.width() > 0 && local.height() > 0) {
        textItem->keepAnchorOnNextLayout(
            QPointF((localAnchor.x() - local.left()) / local.width(),
                    (localAnchor.y() - local.top()) / local.height()),
            anchor);
      }
      currentFont.setPointSizeF(newSize);
      textItem->setFont(currentFont);
    }
    // Emit signal for other selected items
    emit resizeApplied(scaleX, scaleY, anchor);
    return true;
  }

  // Apply scale transformation for non-text items
  if (target)
    scaleInScene(target, scaleX, scaleY, anchor);

  // Emit signal for other selected items to follow
  emit resizeApplied(scaleX, scaleY, anchor);
  return true;
}

QVariant TransformHandleItem::geometryOf(QGraphicsItem *item) {
  if (!item || item->rotation() != 0.0 || item->scale() != 1.0 ||
      !item->transformations().isEmpty())
    return {};
  // Mirrored or turned by quarter turns, the shape's sides still lie along
  // the page, so its geometry can be stretched. Any other angle cannot.
  const QTransform t = item->sceneTransform();
  const auto zero = [](qreal v) { return std::abs(v) < 1e-6; };
  if (!(zero(t.m12()) && zero(t.m21())) && !(zero(t.m11()) && zero(t.m22())))
    return {};
  if (const Attachments::Connector connector = Attachments::asConnector(item))
    return Attachments::sceneLine(connector);
  if (auto *rect = dynamic_cast<QGraphicsRectItem *>(item))
    return rect->rect();
  if (auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(item))
    return ellipse->rect();
  if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(item))
    return QVariant::fromValue(polygon->polygon());
  return {};
}

void TransformHandleItem::setGeometry(QGraphicsItem *item,
                                      const QVariant &geometry) {
  if (!item || !geometry.isValid())
    return;
  if (const Attachments::Connector connector = Attachments::asConnector(item))
    Attachments::setSceneLine(connector, geometry.toLineF());
  else if (auto *rect = dynamic_cast<QGraphicsRectItem *>(item))
    rect->setRect(geometry.toRectF());
  else if (auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(item))
    ellipse->setRect(geometry.toRectF());
  else if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(item))
    polygon->setPolygon(geometry.value<QPolygonF>());
}

namespace {
/// Scale the geometry of a shape, line or arrow along the scene axes about
/// @p anchor, leaving its pen as it is. False for other items.
bool scaleGeometry(QGraphicsItem *item, qreal sx, qreal sy,
                   const QPointF &anchor) {
  if (sx <= 0 || sy <= 0)
    return false; // mirroring is a transform
  const QVariant geometry = TransformHandleItem::geometryOf(item);
  if (!geometry.isValid())
    return false;
  const auto scaled = [&](const QPointF &p) {
    return QPointF(anchor.x() + (p.x() - anchor.x()) * sx,
                   anchor.y() + (p.y() - anchor.y()) * sy);
  };
  if (geometry.typeId() == QMetaType::QLineF) {
    const QLineF line = geometry.toLineF();
    TransformHandleItem::setGeometry(
        item, QLineF(scaled(line.p1()), scaled(line.p2())));
    return true;
  }
  const bool isPolygon = geometry.typeId() != QMetaType::QRectF;
  const QRectF old = isPolygon ? geometry.value<QPolygonF>().boundingRect()
                               : geometry.toRectF();
  // The box that is dragged includes the outline's width, which stays.
  const QRectF outer = item->sceneBoundingRect();
  const QRectF inner = item->mapRectToScene(old);
  QRectF next =
      QRectF(scaled(outer.topLeft()), scaled(outer.bottomRight())).normalized();
  next.adjust(inner.left() - outer.left(), inner.top() - outer.top(),
              inner.right() - outer.right(), inner.bottom() - outer.bottom());
  next.setWidth(qMax(1.0, next.width()));
  next.setHeight(qMax(1.0, next.height()));
  const QRectF local = item->mapRectFromScene(next);
  if (!isPolygon) {
    TransformHandleItem::setGeometry(item, local);
    return true;
  }
  QPolygonF points = geometry.value<QPolygonF>();
  for (QPointF &p : points)
    p = QPointF(
        local.left() +
            (old.width() > 0 ? (p.x() - old.left()) / old.width() : 0.0) *
                local.width(),
        local.top() +
            (old.height() > 0 ? (p.y() - old.top()) / old.height() : 0.0) *
                local.height());
  TransformHandleItem::setGeometry(item, QVariant::fromValue(points));
  return true;
}
} // namespace

void TransformHandleItem::scaleInScene(QGraphicsItem *item, qreal sx, qreal sy,
                                       const QPointF &anchor) {
  if (!item || scaleGeometry(item, sx, sy, anchor))
    return;
  if (item->parentItem() || item->rotation() != 0.0 || item->scale() != 1.0 ||
      !item->transformations().isEmpty()) {
    // Nested items and items using Qt's rotation/scale properties: keep the
    // local-axis behaviour (those transforms would have to be unwound too).
    const QPointF localAnchor = item->mapFromScene(anchor);
    QTransform scaleTransform;
    scaleTransform.translate(localAnchor.x(), localAnchor.y());
    scaleTransform.scale(sx, sy);
    scaleTransform.translate(-localAnchor.x(), -localAnchor.y());
    item->setTransform(item->transform() * scaleTransform);
    const QPointF moved = item->mapToScene(localAnchor);
    item->setPos(item->pos() + (anchor - moved));
    return;
  }
  // scene = transform * translate(pos) (the app only rotates and scales
  // through transform()); apply S in the scene and fold it back into the
  // item transform:  t' = t * T * S * T^-1.
  const QTransform toScene =
      QTransform::fromTranslate(item->pos().x(), item->pos().y());
  QTransform sceneScale;
  sceneScale.translate(anchor.x(), anchor.y());
  sceneScale.scale(sx, sy);
  sceneScale.translate(-anchor.x(), -anchor.y());
  bool invertible = false;
  const QTransform fromScene = toScene.inverted(&invertible);
  if (!invertible)
    return;
  item->setTransform(item->transform() * toScene * sceneScale * fromScene);
}

void TransformHandleItem::applyRotation(const QPointF &mousePos,
                                        Qt::KeyboardModifiers modifiers) {
  QGraphicsItem *target = resolveTargetItem();
  if (!target && !ofSelection_)
    return;

  // Use the pivot captured at press; recomputing the center of the
  // already-rotated bounds each move makes asymmetric items drift.
  const QPointF center = originalBounds_.isValid()
                             ? originalBounds_.center()
                             : targetBoundsInScene().center();

  // Clockwise on screen (QLineF angles run counter-clockwise).
  qreal turned =
      QLineF(center, pressPos_).angle() - QLineF(center, mousePos).angle();
  if (modifiers & Qt::ShiftModifier) {
    // Snap the resulting angle of the item, not just the amount turned.
    const qreal initial = qRadiansToDegrees(
        std::atan2(originalTransform_.m12(), originalTransform_.m11()));
    turned = std::round((initial + turned) / 15.0) * 15.0 - initial;
  }
  const qreal angleDelta = turned - appliedRotation_;
  appliedRotation_ = turned;

  if (!target) { // the whole selection turns
    emit rotationApplied(angleDelta, center);
    return;
  }

  // Get the center in item coordinates
  QPointF localCenter = target->mapFromScene(center);

  // Create rotation transform around center
  QTransform rotateTransform;
  rotateTransform.translate(localCenter.x(), localCenter.y());
  rotateTransform.rotate(angleDelta);
  rotateTransform.translate(-localCenter.x(), -localCenter.y());

  QTransform t = target->transform();
  target->setTransform(t * rotateTransform);

  // Adjust position to keep center fixed
  QPointF newCenterPos = target->mapToScene(localCenter);
  QPointF posAdjust = center - newCenterPos;
  target->setPos(target->pos() + posAdjust);

  // Emit signal for other selected items to follow
  emit rotationApplied(angleDelta, center);
}
