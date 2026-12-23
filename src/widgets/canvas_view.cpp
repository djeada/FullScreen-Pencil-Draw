/**
 * @file canvas_view.cpp
 * @brief Canvas: how far it scrolls, and steps that are undone as one.
 */
#include "../core/action.h"
#include "../core/box_item.h"
#include "../core/item_store.h"
#include "canvas.h"
#include <QMessageBox>
#include <QScrollBar>
#include <QTimer>

// ---------------------------------------------------------------------------
// A drawing without a page has no edges. The view may always be scrolled one
// screen past whatever is drawn and past what is being looked at, so there is
// somewhere to go in every direction, and the scroll bars still show roughly
// where the drawing is.
// ---------------------------------------------------------------------------

void Canvas::updateRoom(const QRectF &destination) {
  if (!scene_ || updatingRoom_)
    return;
  updatingRoom_ = true;
  if (pageFixed_) {
    if (!room_.isNull()) {
      room_ = QRectF();
      setSceneRect(room_); // follow the page
    }
  } else {
    const QRectF visible = mapToScene(viewport()->rect()).boundingRect();
    if (roomStale_) {
      drawnBounds_ = visibleBounds(documentItems());
      roomStale_ = false;
    }
    QRectF needed = visible | scene_->sceneRect();
    if (!drawnBounds_.isNull())
      needed |= drawnBounds_;
    if (!destination.isNull())
      needed |= destination;
    const qreal w = visible.width(), h = visible.height();
    // Moving the limits on every scrolled pixel would make the scroll bars
    // crawl, so they move in whole screens, well before one is reached.
    const QRectF least = needed.adjusted(-w / 2, -h / 2, w / 2, h / 2);
    const QRectF most = needed.adjusted(-2 * w, -2 * h, 2 * w, 2 * h);
    if (!room_.contains(least) || !most.contains(room_)) {
      room_ = needed.adjusted(-w, -h, w, h);
      setSceneRect(room_);
    }
  }
  updatingRoom_ = false;
}

void Canvas::scheduleRoomUpdate() {
  if (roomScheduled_)
    return;
  roomScheduled_ = true;
  QTimer::singleShot(0, this, [this]() {
    roomScheduled_ = false;
    updateRoom();
  });
}

QRectF Canvas::documentRect() const {
  const QRectF rect = scene_ ? scene_->sceneRect() : QRectF();
  if (pageFixed_)
    return rect;
  // Releases that stop at this rectangle can still reach everything.
  const QRectF drawn = visibleBounds(documentItems());
  return drawn.isNull() || rect.contains(drawn)
             ? rect
             : rect.united(
                   drawn.adjusted(-100, -100, 100, 100).toAlignedRect());
}

void Canvas::revealRect(const QRectF &sceneArea) {
  if (sceneArea.isNull())
    return;
  const QRectF visible = mapToScene(viewport()->rect()).boundingRect();
  if (visible.contains(sceneArea))
    return;
  updateRoom(sceneArea);
  if (sceneArea.width() > visible.width() ||
      sceneArea.height() > visible.height())
    fitRectInView(sceneArea.adjusted(-40, -40, 40, 40));
  else
    centerOn(sceneArea.center());
}

// ---------------------------------------------------------------------------
// Several edits, one undo step
// ---------------------------------------------------------------------------

void Canvas::beginActionGroup() {
  if (actionGroupDepth_++ == 0)
    actionGroup_ = std::make_unique<CompositeAction>();
}

void Canvas::endActionGroup() {
  if (actionGroupDepth_ == 0 || --actionGroupDepth_ > 0)
    return;
  std::unique_ptr<CompositeAction> group = std::move(actionGroup_);
  if (group && !group->isEmpty())
    addAction(std::move(group));
}

// ---------------------------------------------------------------------------
// Rounded corners
// ---------------------------------------------------------------------------

qreal Canvas::newCornerRadius() const {
  return roundedCorners_ ? BoxItem::kRounded : 0.0;
}

void Canvas::toggleRoundedCorners() {
  bool rounded = !roundedCorners_;
  if (isSelectionTool() && scene_) {
    // With boxes selected the switch is about them.
    bool any = false, all = true;
    const QList<QGraphicsItem *> selected = scene_->selectedItems();
    for (QGraphicsItem *item : selected) {
      if (const auto *box = dynamic_cast<BoxItem *>(item)) {
        any = true;
        all = all && box->cornerRadius() > 0;
      }
    }
    if (any)
      rounded = !all;
  }
  if (rounded != roundedCorners_) {
    roundedCorners_ = rounded;
    if (scene_)
      scene_->setProperty("cornerRadius", newCornerRadius());
  }
  emit roundedCornersChanged(roundedCorners_);
  if (isSelectionTool())
    restyleSelection(QString(), [this](Style &style) {
      if (style.corner >= 0)
        style.corner = newCornerRadius();
    });
}

// ---------------------------------------------------------------------------
// Drawings nobody is looking at
// ---------------------------------------------------------------------------

void Canvas::newDrawing(const QSize &size, const QColor &background) {
  newCanvas(qMax(1, size.width()), qMax(1, size.height()), background);
  if (size.isEmpty()) {
    pageFixed_ = false;
    scene_->setSceneRect(0, 0, 3000, 2000); // as at the start
  }
}

void Canvas::reportProblem(const QString &title, const QString &text) {
  problem_ = text;
  if (!unattended_)
    QMessageBox::warning(this, title, text);
}
