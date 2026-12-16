/**
 * @file eraser_tool.cpp
 * @brief Eraser tool implementation.
 */
#include "eraser_tool.h"
#include "../core/scene_controller.h"
#include "../core/scene_renderer.h"
#include "../widgets/brush_stroke_item.h"
#include "../widgets/raster_layer_item.h"
#include "../widgets/transform_handle_item.h"
#include <QGraphicsItemGroup>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QtMath>

namespace {
// Smallest eraser that is still comfortable to aim, in screen pixels.
constexpr qreal kMinimumEraserPixels = 10.0;

// What is actually painted: the inside of an unfilled shape is empty, so
// touching it must not erase the shape.
QPainterPath drawnArea(const QGraphicsItem *item) {
  const auto *shape = dynamic_cast<const QAbstractGraphicsShapeItem *>(item);
  if (!shape || shape->brush().style() != Qt::NoBrush)
    return item->shape();
  QPainterPath geometry;
  if (auto *rect = dynamic_cast<const QGraphicsRectItem *>(item)) {
    geometry.addRect(rect->rect());
  } else if (auto *ellipse = dynamic_cast<const QGraphicsEllipseItem *>(item)) {
    geometry.addEllipse(ellipse->rect());
  } else if (auto *polygon = dynamic_cast<const QGraphicsPolygonItem *>(item)) {
    geometry.addPolygon(polygon->polygon());
    geometry.closeSubpath();
  } else if (auto *path = dynamic_cast<const QGraphicsPathItem *>(item)) {
    geometry = path->path();
  } else {
    return item->shape();
  }
  QPainterPathStroker stroker;
  stroker.setWidth(qMax<qreal>(1.0, shape->pen().widthF()));
  return stroker.createStroke(geometry);
}
} // namespace

EraserTool::EraserTool(SceneRenderer *renderer)
    : Tool(renderer), eraserPreview_(nullptr) {}

EraserTool::~EraserTool() {
  // Preview is owned by the scene, don't delete here
}

void EraserTool::activate() {
  if (!eraserPreview_) {
    QPen outline(Qt::gray);
    outline.setCosmetic(true); // one screen pixel at any zoom
    eraserPreview_ = renderer_->scene()->addEllipse(
        0, 0, diameter(), diameter(), outline, QBrush(Qt::NoBrush));
    eraserPreview_->setZValue(1e9); // above all layer content
    // Do NOT register with ItemStore - this is a UI helper, not user content.
    // Registering would cause it to be deleted by SceneController::clearAll()
    // while this tool still holds a raw pointer to it.
  }
  eraserPreview_->show();
}

void EraserTool::deactivate() {
  sweeping_ = false;
  renderer_->endActionGroup(); // switching tools mid-drag closes the step
  if (eraserPreview_) {
    eraserPreview_->hide();
    // Keep the item in the scene for reuse - don't delete it
    // The scene will clean it up when destroyed
  }
}

void EraserTool::mousePressEvent(QMouseEvent *event, const QPointF &scenePos) {
  if (event->button() == Qt::LeftButton) {
    // Everything one drag erases becomes a single undo step (instead of one
    // entry per item flooding the history).
    renderer_->beginActionGroup();
    sweeping_ = false;
    sweepTo(scenePos);
  }
}

void EraserTool::mouseMoveEvent(QMouseEvent *event, const QPointF &scenePos) {
  updatePreview(scenePos);
  if (event->buttons() & Qt::LeftButton) {
    sweepTo(scenePos);
  }
}

void EraserTool::mouseReleaseEvent(QMouseEvent *event,
                                   const QPointF &scenePos) {
  if (!event || event->button() == Qt::LeftButton) {
    if (sweeping_)
      sweepTo(scenePos);
    sweeping_ = false;
    renderer_->endActionGroup();
  }
}

qreal EraserTool::diameter() const {
  qreal scale = 1.0;
  const QList<QGraphicsView *> views = renderer_->scene()->views();
  if (!views.isEmpty()) {
    // Not m11() alone: that is zero when the view is turned by 90 degrees.
    const QTransform transform = views.first()->transform();
    scale = qMax(0.001, std::hypot(transform.m11(), transform.m12()));
  }
  return qMax<qreal>(kMinimumEraserPixels, renderer_->eraserPen().width()) /
         scale;
}

void EraserTool::sweepTo(const QPointF &point) {
  const QPointF from = sweeping_ ? lastPoint_ : point;
  lastPoint_ = point;
  sweeping_ = true;

  // A quick drag jumps much further than the eraser is wide, so cover the
  // whole way here. Short pieces keep the pixel tests accurate.
  const qreal size = diameter();
  const int pieces = qMax(1, qCeil(QLineF(from, point).length() / (4 * size)));
  for (int i = 0; i < pieces; ++i) {
    const QPointF a = from + (point - from) * (qreal(i) / pieces);
    const QPointF b = from + (point - from) * (qreal(i + 1) / pieces);
    QPainterPath area;
    if (QLineF(a, b).length() < 0.01) {
      area.addEllipse(b, size / 2, size / 2);
    } else {
      QPainterPath line(a);
      line.lineTo(b);
      QPainterPathStroker stroker;
      stroker.setWidth(size);
      stroker.setCapStyle(Qt::RoundCap);
      area = stroker.createStroke(line);
      area.setFillRule(Qt::WindingFill);
    }
    eraseArea(area);
  }
}

void EraserTool::eraseArea(const QPainterPath &erasePath) {
  QGraphicsScene *scene = renderer_->scene();
  SceneController *controller = renderer_->sceneController();
  QList<QGraphicsItem *> itemsToRemove;

  QGraphicsItem *background = renderer_->backgroundImageItem();
  for (QGraphicsItem *item :
       scene->items(erasePath.boundingRect(), Qt::IntersectsItemBoundingRect)) {
    // A group's own shape is its whole bounding box: test its children's
    // real shapes instead (they are in this list too).
    if (item->type() == QGraphicsItemGroup::Type)
      continue;
    // Erase whole top-level items: removing a group child on its own would
    // detach it from its arrow/group and undo would restore it misplaced.
    QGraphicsItem *target = item->topLevelItem();
    if (target == eraserPreview_ || target == background ||
        target->type() == TransformHandleItem::Type ||
        target->type() == RasterLayerItem::Type ||
        itemsToRemove.contains(target))
      continue;
    // Hidden or locked objects are never erased.
    if (!target->isVisible() ||
        target->data(0).toString() == QLatin1String("locked"))
      continue;

    bool hit = false;
    if (dynamic_cast<QGraphicsPixmapItem *>(item) ||
        dynamic_cast<BrushStrokeItem *>(item)) {
      // Raster objects: only their visible pixels count, so touching the
      // transparent part of a large image does not delete it.
      hit = erasePath.intersects(item->sceneBoundingRect()) &&
            PixelEditAction::hitsOpaquePixels(item, erasePath);
    } else {
      // Test what is drawn, not the bounding box: touching the empty inside
      // of a diagonal line's box or of an outline must not erase it.
      hit = erasePath.intersects(item->sceneTransform().map(drawnArea(item)));
    }
    if (hit)
      itemsToRemove.append(target);
  }

  for (QGraphicsItem *item : itemsToRemove) {
    // First add to undo stack
    renderer_->addDeleteAction(item);

    // Then actually remove the item
    if (controller) {
      controller->removeItem(item, true); // Keep for undo
    } else {
      scene->removeItem(item);
      renderer_->onItemRemoved(item);
    }
  }
}

void EraserTool::updatePreview(const QPointF &pos) {
  if (!eraserPreview_)
    return;

  const qreal size = diameter();
  eraserPreview_->setRect(pos.x() - size / 2, pos.y() - size / 2, size, size);
  if (!eraserPreview_->isVisible()) {
    eraserPreview_->show();
  }
}

void EraserTool::hidePreview() {
  if (eraserPreview_) {
    eraserPreview_->hide();
  }
}
