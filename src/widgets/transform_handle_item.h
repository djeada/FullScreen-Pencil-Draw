/**
 * @file transform_handle_item.h
 * @brief Visual transform handles for resize and rotate operations.
 *
 * Items are tracked by ItemId only - never by raw pointer.
 */
#ifndef TRANSFORM_HANDLE_ITEM_H
#define TRANSFORM_HANDLE_ITEM_H

#include <QBrush>
#include <QGraphicsItem>
#include <QGraphicsRectItem>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QPen>
#include <QVariant>

#include "../core/item_id.h"

class SceneRenderer;
class ItemStore;

/**
 * @brief Enum for handle types
 */
enum class HandleType {
  None,
  TopLeft,
  TopCenter,
  TopRight,
  MiddleLeft,
  MiddleRight,
  BottomLeft,
  BottomCenter,
  BottomRight,
  Rotate
};

/**
 * @brief Visual overlay for transform handles on selected items.
 *
 * This class creates a professional-looking selection box with:
 * - 8 resize handles at corners and edges
 * - A rotation handle above the selection
 * - Visual feedback during transforms
 *
 * Corner drags keep the proportions of pictures, writing and diagram symbols
 * and resize plain shapes freely; Shift does the opposite. Shift while
 * rotating snaps to 15 degree steps.
 */
class TransformHandleItem : public QGraphicsObject {
  Q_OBJECT

public:
  /**
   * @brief Scale @p item by (sx, sy) along the *scene* axes, keeping the scene
   *        point @p anchor fixed.
   *
   * Scaling in the item's own axes (the old behaviour) stretched a rotated
   * item along the wrong direction when a bounding-box handle was dragged.
   */
  static void scaleInScene(QGraphicsItem *item, qreal sx, qreal sy,
                           const QPointF &anchor);

  /// The geometry of a plain shape, line or arrow, which resizing changes in
  /// place of its transform (that would thicken its outline too). Invalid
  /// for anything else.
  static QVariant geometryOf(QGraphicsItem *item);
  static void setGeometry(QGraphicsItem *item, const QVariant &geometry);

  /// True for the one box around several selected objects.
  bool isForSelection() const { return ofSelection_; }

  /// The box the handles sit on, in scene coordinates.
  QRectF targetRect() const { return targetBoundsInScene(); }

  // Custom type for qgraphicsitem_cast
  enum { Type = UserType + 100 };
  int type() const override { return Type; }

  /**
   * @brief Construct with ItemId for safe reference
   * @param targetId The ItemId of the target item
   * @param store The ItemStore to resolve the item from
   * @param renderer The SceneRenderer for undo/redo
   * @param parent Optional parent item
   */
  TransformHandleItem(const ItemId &targetId, ItemStore *store,
                      SceneRenderer *renderer, QGraphicsItem *parent = nullptr);

  ~TransformHandleItem() override;

  QRectF boundingRect() const override;
  QPainterPath shape() const override;
  void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
             QWidget *widget) override;

  /**
   * @brief Update the handles to match the target item's bounds
   */
  void updateHandles();

  /**
   * @brief Get the target item being transformed
   * @note Always resolves from ItemStore for safety.
   */
  QGraphicsItem *targetItem() const;

  /**
   * @brief Get the target item's ItemId
   * @return The ItemId, or null if not set
   */
  ItemId targetItemId() const { return targetItemId_; }

  /**
   * @brief Set the ItemStore for ID-based resolution
   * @param store The ItemStore to use
   */
  void setItemStore(ItemStore *store) { itemStore_ = store; }

  /**
   * @brief Clear the target item reference (should be called before target is
   * deleted)
   */
  void clearTargetItem();

  /**
   * @brief Check if currently transforming
   */
  bool isTransforming() const { return isTransforming_; }

signals:
  /**
   * @brief Emitted when a transform operation begins (mouse press on handle)
   */
  void transformStarted();

  /**
   * @brief Emitted when a transform operation is completed
   */
  void transformCompleted();

  /**
   * @brief Emitted during resize to allow syncing other selected items
   * @param scaleX Horizontal scale factor
   * @param scaleY Vertical scale factor
   * @param anchor Anchor point in scene coordinates
   */
  void resizeApplied(qreal scaleX, qreal scaleY, const QPointF &anchor);

  /**
   * @brief Emitted before each step of a resize: put the objects back as they
   * were grabbed. The scales that follow are measured from there.
   */
  void resizeRestarted();

  /**
   * @brief Emitted during rotation to allow syncing other selected items
   * @param angleDelta Rotation angle in degrees
   * @param center Center of rotation in scene coordinates
   */
  void rotationApplied(qreal angleDelta, const QPointF &center);

protected:
  QVariant itemChange(GraphicsItemChange change,
                      const QVariant &value) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent *event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override;
  bool sceneEventFilter(QGraphicsItem *watched, QEvent *event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;

private:
  // Handle constants (scene units at 100% zoom; scaled by the current
  // view transform so handles keep a constant on-screen size)
  static constexpr qreal HANDLE_SIZE = 10.0;
  static constexpr qreal HANDLE_HALF = HANDLE_SIZE / 2.0;
  static constexpr qreal ROTATION_HANDLE_OFFSET = 30.0;
  static constexpr qreal ROTATION_HANDLE_RADIUS = 7.0;
  static constexpr qreal SELECTION_BORDER_WIDTH = 1.5;

  // Current view scale (1.0 when no view is available)
  qreal viewScale() const;
  qreal effectiveHandleSize() const { return HANDLE_SIZE / viewScale(); }
  qreal effectiveRotationOffset() const {
    return ROTATION_HANDLE_OFFSET / viewScale();
  }
  qreal effectiveRotationRadius() const {
    return ROTATION_HANDLE_RADIUS / viewScale();
  }
  QPointF rotationHandleCenter(const QRectF &bounds) const;

  // Colors for professional appearance
  static inline const QColor HANDLE_FILL_COLOR = QColor(255, 255, 255);
  static inline const QColor HANDLE_BORDER_COLOR = QColor(0, 120, 215);
  static inline const QColor SELECTION_BORDER_COLOR = QColor(0, 120, 215);
  static inline const QColor ROTATION_HANDLE_COLOR = QColor(76, 175, 80);

  ItemId targetItemId_;
  ItemStore *itemStore_;
  SceneRenderer *renderer_;
  bool sceneEventFilterInstalled_;

  // State
  bool isTransforming_;
  HandleType activeHandle_;
  QPointF lastMousePos_;
  QPointF pressPos_;
  QPointF transformOrigin_;
  qreal appliedRotation_ = 0.0; ///< clockwise degrees since the press

  // Pre-transform state for undo
  QTransform originalTransform_;
  QPointF originalPos_;
  QRectF originalBounds_;

  // Original item flags to restore after transform
  bool wasMovable_;
  bool wasSelectable_;
  bool ofSelection_ = false;

  // Cached bounds for detecting target item movement
  mutable QRectF cachedTargetBounds_;
  // View scale the cached geometry was computed for; handle sizes are
  // scale-dependent, so a zoom change must invalidate the bounding rect.
  mutable qreal cachedViewScale_ = 1.0;
  // Previous bounds to invalidate during repaint (ensures old anchor positions
  // are cleared)
  mutable QRectF previousTargetBounds_;

  // Helper methods
  HandleType handleAtPoint(const QPointF &pos) const;
  QRectF handleRect(HandleType type) const;
  QCursor cursorForHandle(HandleType type) const;
  /// @return false if the step was rejected (e.g. below minimum size).
  bool applyResize(const QPointF &mousePos, Qt::KeyboardModifiers modifiers);
  void applyRotation(const QPointF &mousePos, Qt::KeyboardModifiers modifiers);
  /// Whether a corner drag keeps proportions when Shift is not held.
  bool keepsAspectByDefault() const;
  QRectF targetBoundsInScene() const;
  void ensureSceneEventFilter();

  /**
   * @brief Resolve targetItem_ from targetItemId_ if needed
   * @return The resolved item, or nullptr if not found
   */
  QGraphicsItem *resolveTargetItem() const;
};

#endif // TRANSFORM_HANDLE_ITEM_H
