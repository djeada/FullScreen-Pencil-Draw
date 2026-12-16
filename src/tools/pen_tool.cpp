/**
 * @file pen_tool.cpp
 * @brief Freehand drawing tool implementation.
 */
#include "pen_tool.h"
#include "../core/scene_controller.h"
#include "../core/scene_renderer.h"
#include "../widgets/brush_stroke_item.h"

PenTool::PenTool(SceneRenderer *renderer)
    : Tool(renderer), currentPath_(nullptr), currentStroke_(nullptr),
      currentItem_(nullptr), currentItemId_() {}

PenTool::~PenTool() = default;

void PenTool::mousePressEvent(QMouseEvent *event, const QPointF &scenePos) {
  if (event->button() !=
      Qt::LeftButton) // not buttons(): extra presses mid-drag
    return;

  const BrushTip &tip = renderer_->currentBrushTip();
  bool useStroke = (tip.shape() != BrushTipShape::Round);

  if (useStroke) {
    // Custom brush tip: use BrushStrokeItem
    QPen pen = renderer_->currentPen();
    currentStroke_ = new BrushStrokeItem(tip, pen.widthF(), pen.color(),
                                         pen.color().alphaF());
    currentStroke_->setFlags(QGraphicsItem::ItemIsSelectable |
                             QGraphicsItem::ItemIsMovable);
    currentItem_ = currentStroke_;
    currentPath_ = nullptr;
  } else {
    // Default round tip: use existing QGraphicsPathItem path
    currentPath_ = new QGraphicsPathItem();
    currentPath_->setPen(renderer_->currentPen());
    currentPath_->setFlags(QGraphicsItem::ItemIsSelectable |
                           QGraphicsItem::ItemIsMovable);

    QPainterPath path;
    path.moveTo(scenePos);
    currentPath_->setPath(path);
    currentItem_ = currentPath_;
    currentStroke_ = nullptr;
  }

  // Use SceneController if available, otherwise fall back to direct scene
  // access
  SceneController *controller = renderer_->sceneController();
  if (controller) {
    currentItemId_ = controller->addItem(currentItem_);
  } else {
    renderer_->scene()->addItem(currentItem_);
    currentItemId_ = renderer_->registerItem(currentItem_);
  }

  pointBuffer_.clear();
  pointBuffer_.append(scenePos);

  if (useStroke) {
    currentStroke_->addPoint(scenePos);
  }

  // Undo entry is pushed on release so a bare click doesn't commit an
  // invisible zero-length item into scene/history.
}

void PenTool::mouseMoveEvent(QMouseEvent *event, const QPointF &scenePos) {
  if (event->buttons() & Qt::LeftButton) {
    if (currentStroke_) {
      currentStroke_->addPoint(scenePos);
    } else {
      addPoint(scenePos);
    }
  }
}

void PenTool::mouseReleaseEvent(QMouseEvent *event,
                                const QPointF & /*scenePos*/) {
  if (!event || event->button() != Qt::LeftButton)
    return; // ignore other-button releases mid-stroke

  // The spline lags two samples behind the cursor (and a stroke of fewer
  // than four samples has no segment at all), so finish the tail; otherwise
  // short strokes vanished and long ones lost their last stretch.
  if (currentPath_ && pointBuffer_.size() >= 2) {
    const int n = pointBuffer_.size();
    QPainterPath path = currentPath_->path();
    if (n >= MIN_POINTS_FOR_SPLINE) {
      const QPointF p0 = pointBuffer_.at(n - 3);
      const QPointF p1 = pointBuffer_.at(n - 2);
      const QPointF p2 = pointBuffer_.at(n - 1);
      path.cubicTo(p1 + (p2 - p0) / 6.0, p2 - (p2 - p1) / 6.0, p2);
    } else {
      for (int i = 1; i < n; ++i)
        path.lineTo(pointBuffer_.at(i));
    }
    currentPath_->setPath(path);
  }
  // A single-sample click still produces a visible dot with the path pen.
  if (currentPath_ && pointBuffer_.size() <= 1) {
    const QPointF pt =
        pointBuffer_.isEmpty() ? QPointF() : pointBuffer_.constFirst();
    QPainterPath dotPath = currentPath_->path();
    dotPath.lineTo(pt + QPointF(0.01, 0.01));
    currentPath_->setPath(dotPath);
  }
  if (currentStroke_) {
    currentStroke_->finishStroke();
  }
  if (currentItem_) {
    renderer_->addDrawAction(currentItem_);
  }
  currentPath_ = nullptr;
  currentStroke_ = nullptr;
  currentItem_ = nullptr;
  currentItemId_ = ItemId();
  pointBuffer_.clear();
}

void PenTool::deactivate() {
  // Clean up any in-progress stroke
  if (currentItem_) {
    SceneController *controller = renderer_->sceneController();
    if (controller && currentItemId_.isValid()) {
      controller->removeItem(currentItemId_, false); // Don't keep for undo
    } else if (currentItem_->scene()) {
      renderer_->scene()->removeItem(currentItem_);
      delete currentItem_;
    }
    currentPath_ = nullptr;
    currentStroke_ = nullptr;
    currentItem_ = nullptr;
    currentItemId_ = ItemId();
  }
  pointBuffer_.clear();
  Tool::deactivate();
}

void PenTool::addPoint(const QPointF &point) {
  if (!currentPath_)
    return;

  pointBuffer_.append(point);

  if (pointBuffer_.size() >= MIN_POINTS_FOR_SPLINE) {
    // Use Catmull-Rom spline interpolation for smooth curves
    QPointF p0 = pointBuffer_.at(pointBuffer_.size() - MIN_POINTS_FOR_SPLINE);
    QPointF p1 =
        pointBuffer_.at(pointBuffer_.size() - MIN_POINTS_FOR_SPLINE + 1);
    QPointF p2 =
        pointBuffer_.at(pointBuffer_.size() - MIN_POINTS_FOR_SPLINE + 2);
    QPointF p3 =
        pointBuffer_.at(pointBuffer_.size() - MIN_POINTS_FOR_SPLINE + 3);

    QPainterPath path = currentPath_->path();
    path.cubicTo(p1 + (p2 - p0) / 6.0, p2 - (p3 - p1) / 6.0, p2);
    currentPath_->setPath(path);
  }

  if (pointBuffer_.size() > MIN_POINTS_FOR_SPLINE) {
    pointBuffer_.removeFirst();
  }
}
