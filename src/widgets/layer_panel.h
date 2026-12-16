/**
 * @file layer_panel.h
 * @brief Layer panel widget for managing layers.
 */
#ifndef LAYER_PANEL_H
#define LAYER_PANEL_H

#include "../core/item_id.h"
#include <QComboBox>
#include <QDockWidget>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QList>
#include <QPoint>
#include <QPushButton>
#include <QSlider>
#include <QTreeWidget>
#include <QUuid>
#include <functional>
#include <memory>
#include <vector>

class Action;
class LayerManager;
struct LayerStackState;
class Layer;
class ItemStore;
class QGraphicsItem;
class Canvas;

/**
 * @brief Custom tree widget that handles drag-and-drop reordering of items.
 */
class LayerTreeWidget : public QTreeWidget {
  Q_OBJECT

public:
  explicit LayerTreeWidget(QWidget *parent = nullptr);

  void setLayerManager(LayerManager *manager) { layerManager_ = manager; }

signals:
  /// Object rows were dropped: move @p ids (bottom-most first) to stack
  /// position @p index (counted without them) of layer @p layerId.
  void itemsDropped(const QList<ItemId> &ids, const QUuid &layerId, int index);
  /// A layer row was dropped: move that layer to stack index @p index.
  void layerDropped(const QUuid &layerId, int index);

protected:
  void drawBranches(QPainter *painter, const QRect &rect,
                    const QModelIndex &index) const override;
  void dropEvent(QDropEvent *event) override;

private:
  void dropLayer(QTreeWidgetItem *source, QTreeWidgetItem *target,
                 DropIndicatorPosition position);
  void dropItems(QTreeWidgetItem *target, DropIndicatorPosition position);

  LayerManager *layerManager_ = nullptr;
};

/**
 * @brief A dock widget panel for managing layers.
 *
 * Provides a visual interface for creating, deleting, reordering,
 * and modifying layer properties. Shows elements nested under their
 * layers with drag-and-drop reordering support.
 */
class LayerPanel : public QDockWidget {
  Q_OBJECT

public:
  explicit LayerPanel(LayerManager *manager, QWidget *parent = nullptr);
  ~LayerPanel() override;

  /**
   * @brief Set the canvas for selection synchronization
   */
  void setCanvas(Canvas *canvas);

  /**
   * @brief Set the ItemStore for item type lookups
   */
  void setItemStore(ItemStore *store);

public slots:
  /// Add a vector layer on top and make it active (undoable).
  void onAddLayer();
  /// Add a raster (pixel) layer: the Pen paints pixels on it and the
  /// Pixel Eraser erases them.
  void onAddRasterLayer();
  /**
   * @brief Refresh the layer list display
   */
  void refreshLayerList();

  /**
   * @brief Update selection highlight from canvas selection
   */
  void onCanvasSelectionChanged();

signals:
  /**
   * @brief Emitted when a new layer should be created
   */
  void addLayerRequested();

  /**
   * @brief Emitted when the selected layer should be deleted
   */
  void deleteLayerRequested();

  /**
   * @brief Emitted when a layer is selected
   * @param index The selected layer index
   */
  void layerSelected(int index);

private slots:
  void onDeleteLayer();
  void onMoveLayerUp();
  void onMoveLayerDown();
  void onDuplicateLayer();
  void onMergeDown();
  void onMergeSelectedItems();
  void onFlattenAll();
  void onTreeSelectionChanged();
  void onOpacityChanged(int value);
  void onBlendModeChanged(int index);
  void onVisibilityToggled();
  void onLockToggled();
  void onItemsDropped(const QList<ItemId> &ids, const QUuid &layerId,
                      int index);
  void onLayerDropped(const QUuid &layerId, int index);
  void onLayerTreeContextMenuRequested(const QPoint &pos);
  void onRenameLayer();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  /// Push an undo step restoring the layer stack to @p before, together
  /// with the @p pixelEdits made as part of the same operation.
  void recordLayerStructureChange(
      const QString &description, const LayerStackState &before,
      std::vector<std::unique_ptr<Action>> pixelEdits = {});
  /// After a merge, turn stacked pixel content of the active layer into one
  /// paintable surface.
  std::vector<std::unique_ptr<Action>> combineMergedPixels();
  /// Push an undo step for a change to one property of the layer @p id.
  void recordLayerEdit(const QString &description, const QUuid &id,
                       std::function<void(Layer &)> undo,
                       std::function<void(Layer &)> redo);
  void recordOpacityChange(const QUuid &id, qreal from, qreal to);
  void addRasterOrVectorLayer(const QString &name, bool raster);
  void refreshItemLabels();
  void showStatus(const QString &message);
  /// The opacity slider is being dragged: recorded as one step on release.
  QUuid opacityDragLayer_;
  qreal opacityDragStart_ = 1.0;
  bool labelRefreshPending_ = false;
  LayerManager *layerManager_;
  ItemStore *itemStore_;
  Canvas *canvas_;
  LayerTreeWidget *layerTree_;
  QPushButton *addButton_;
  QPushButton *deleteButton_;
  QPushButton *moveUpButton_;
  QPushButton *moveDownButton_;
  QPushButton *duplicateButton_;
  QPushButton *mergeButton_;
  QPushButton *mergeItemsButton_;
  QPushButton *flattenButton_;
  QPushButton *visibilityButton_;
  QPushButton *lockButton_;
  QSlider *opacitySlider_;
  QLabel *opacityLabel_;
  QComboBox *blendModeCombo_;
  bool updatingSelection_;

  void setupUI();
  void applyTheme();
  void updateButtonStates();
  void updatePropertyControls();
  QString itemDescription(const ItemId &id) const;
  /// "Rectangle 2": the number is fixed for the lifetime of the object.
  QString numberedName(QGraphicsItem *item, const QString &kind) const;
  void assignObjectNumbers();
  QIcon itemThumbnail(const ItemId &id) const;
  mutable QHash<QString, int> nameCounters_;
  bool showThumbnails_ = true;

public:
  // Custom data roles (public for LayerTreeWidget access)
  static constexpr int LayerIdRole = Qt::UserRole + 1;
  static constexpr int ItemIdRole = Qt::UserRole + 2;
  static constexpr int IsLayerRole = Qt::UserRole + 3;
  static constexpr int ItemIndexRole = Qt::UserRole + 4;
};

#endif // LAYER_PANEL_H
