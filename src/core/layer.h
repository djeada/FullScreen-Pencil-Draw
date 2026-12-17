/**
 * @file layer.h
 * @brief Layer system for managing graphics elements.
 *
 * This file defines the Layer class and LayerManager for organizing
 * graphics into separate, manageable layers. This enables professional
 * workflows with raster and vector graphics mixed together.
 */
#ifndef LAYER_H
#define LAYER_H

#include <QColor>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QList>
#include <QObject>
#include <QPainter>
#include <QString>
#include <QUuid>
#include <functional>
#include <memory>
#include <vector>

#include "item_id.h"

class ItemStore;
class SceneController;

/**
 * @brief Represents a single layer in the canvas.
 *
 * Layers provide a way to organize graphics into separate groups
 * that can be independently shown, hidden, locked, and reordered.
 */
class Layer {
public:
  /**
   * @brief Layer type enumeration
   */
  enum class Type {
    Vector, ///< Vector graphics layer (shapes, paths, text)
    Raster, ///< Raster graphics layer (images, pixels)
    Mixed   ///< Mixed content layer
  };

  /**
   * @brief Blend mode for layer compositing
   */
  enum class BlendMode {
    Normal,     ///< Standard alpha compositing (source over)
    Multiply,   ///< Darkens by multiplying colors
    Screen,     ///< Lightens by inverting, multiplying, inverting
    Overlay,    ///< Combines Multiply and Screen
    Darken,     ///< Keeps the darker of source and destination
    Lighten,    ///< Keeps the lighter of source and destination
    ColorDodge, ///< Brightens destination by decreasing contrast
    ColorBurn,  ///< Darkens destination by increasing contrast
    HardLight,  ///< Combines Multiply and Screen based on source
    SoftLight,  ///< Softer version of Hard Light
    Difference, ///< Subtracts the darker from the lighter
    Exclusion   ///< Similar to Difference but lower contrast
  };

  /**
   * @brief Construct a new Layer
   * @param name Display name for the layer
   * @param type The type of layer
   */
  explicit Layer(const QString &name = "Layer", Type type = Type::Vector);
  ~Layer();

  // Non-copyable
  Layer(const Layer &) = delete;
  Layer &operator=(const Layer &) = delete;

  // Movable
  Layer(Layer &&) noexcept;
  Layer &operator=(Layer &&) noexcept;

  /**
   * @brief Get the unique identifier for this layer
   * @return The layer's UUID
   */
  QUuid id() const { return id_; }

  /// Restore a saved identity (project loading only).
  void setId(const QUuid &id) {
    if (!id.isNull())
      id_ = id;
  }

  /**
   * @brief Get the layer name
   * @return The display name
   */
  QString name() const { return name_; }

  /**
   * @brief Set the layer name
   * @param name New display name
   */
  void setName(const QString &name) { name_ = name; }

  /**
   * @brief Check if the layer is visible
   * @return true if visible
   */
  bool isVisible() const { return visible_; }

  /**
   * @brief Set layer visibility
   * @param visible Whether to show the layer
   */
  void setVisible(bool visible);

  /**
   * @brief Check if the layer is locked
   * @return true if locked (non-editable)
   */
  bool isLocked() const { return locked_; }

  /**
   * @brief Set layer lock state
   * @param locked Whether to lock the layer
   */
  void setLocked(bool locked);

  /**
   * @brief Get the layer opacity
   * @return Opacity value (0.0 to 1.0)
   */
  qreal opacity() const { return opacity_; }

  /**
   * @brief Set the layer opacity
   * @param opacity New opacity value (0.0 to 1.0)
   */
  void setOpacity(qreal opacity);

  /**
   * @brief Get the layer blend mode
   * @return The current blend mode
   */
  BlendMode blendMode() const { return blendMode_; }

  /**
   * @brief Set the layer blend mode
   * @param mode The blend mode to use for compositing
   */
  void setBlendMode(BlendMode mode) { blendMode_ = mode; }

  /**
   * @brief Convert the layer blend mode to a QPainter::CompositionMode
   * @return The corresponding QPainter::CompositionMode
   */
  static QPainter::CompositionMode toCompositionMode(BlendMode mode);

  /// An object's own opacity, which its layer's opacity multiplies.
  static qreal ownOpacity(const QGraphicsItem *item);

  /**
   * @brief Get the layer type
   * @return The layer type
   */
  Type type() const { return type_; }

  void setType(Type type) { type_ = type; }

  /**
   * @brief Add an item to this layer
   * @param item The graphics item to add
   */
  void addItem(QGraphicsItem *item);

  /**
   * @brief Add an item to this layer by ItemId
   * @param id The ItemId of the item to add
   * @param store The ItemStore to resolve the item from
   */
  void addItem(const ItemId &id, ItemStore *store);

  /**
   * @brief Remove an item from this layer
   * @param item The item to remove
   * @return true if the item was found and removed
   */
  bool removeItem(QGraphicsItem *item);

  /**
   * @brief Remove an item from this layer by ItemId
   * @param id The ItemId of the item to remove
   * @return true if the item was found and removed
   */
  bool removeItem(const ItemId &id);

  /**
   * @brief Get all items in this layer (resolved from ItemStore)
   * @return List of graphics items (resolved at call time, safe from dangling)
   * @note Returns empty list if no ItemStore is set
   */
  QList<QGraphicsItem *> items() const;

  /**
   * @brief Get all ItemIds in this layer
   * @return List of ItemIds
   */
  const QList<ItemId> &itemIds() const { return itemIds_; }

  /**
   * @brief Check if an item belongs to this layer
   * @param item The item to check
   * @return true if the item is in this layer
   */
  bool containsItem(QGraphicsItem *item) const;

  /**
   * @brief Check if an item belongs to this layer by ItemId
   * @param id The ItemId to check
   * @return true if the item is in this layer
   */
  bool containsItem(const ItemId &id) const;

  /**
   * @brief Move an item one position up (higher z-order) within this layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemUp(const ItemId &id);

  /**
   * @brief Move an item one position down (lower z-order) within this layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemDown(const ItemId &id);

  /**
   * @brief Move an item to the top (highest z-order) within this layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemToTop(const ItemId &id);

  /**
   * @brief Move an item to the bottom (lowest z-order) within this layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemToBottom(const ItemId &id);

  /**
   * @brief Move an item from one index to another within this layer
   * @param fromIndex The current index of the item
   * @param toIndex The target index
   * @return true if the item was moved
   */
  bool moveItem(int fromIndex, int toIndex);

  /**
   * @brief Get the z-order index of an item within this layer
   * @param id The ItemId to look up
   * @return The index, or -1 if not found
   */
  int indexOfItem(const ItemId &id) const;

  /**
   * @brief Clear all items from the layer
   * @note Items are not deleted, only removed from the layer
   */
  void clear();

  /**
   * @brief Get the number of items in this layer
   * @return Item count
   */
  int itemCount() const { return itemIds_.size(); }

  /**
   * @brief Set the ItemStore for this layer (for ID-based operations)
   * @param store The ItemStore to use
   */
  void setItemStore(ItemStore *store) { itemStore_ = store; }

  /// Called whenever the list of items in this layer changes.
  void setChangeCallback(std::function<void()> callback) {
    changed_ = std::move(callback);
  }

  /// Index @p item held when it was last taken out of a layer with
  /// removeItem(QGraphicsItem *), or -1.
  static int removedFromIndex(const QGraphicsItem *item);
  /// Make the next addItem() of @p item insert it at @p index instead of on
  /// top, to restore the stacking order when an edit is undone.
  static void setRestoreIndex(QGraphicsItem *item, int index);

private:
  QUuid id_;
  QString name_;
  Type type_;
  bool visible_;
  bool locked_;
  qreal opacity_;
  BlendMode blendMode_;
  QList<ItemId> itemIds_; // Primary storage: stable ItemIds
  ItemStore *itemStore_;  // For resolving ItemIds to items
  std::function<void()> changed_;

  void insertId(const ItemId &id, QGraphicsItem *item);
  void notifyChanged() const {
    if (changed_)
      changed_();
  }
  void updateItemsVisibility();
  void updateItemsOpacity();
  void applyLockToItem(QGraphicsItem *item) const;
};

/**
 * @brief Manages a collection of layers.
 *
 * The LayerManager provides centralized control over all layers,
 * including creation, deletion, reordering, and selection.
 */
/// Everything about one layer except its items' own content, for undoing
/// structural edits (merge, flatten) that only move items between layers.
struct LayerState {
  QUuid id;
  QString name;
  Layer::Type type = Layer::Type::Vector;
  bool visible = true;
  bool locked = false;
  qreal opacity = 1.0;
  Layer::BlendMode blendMode = Layer::BlendMode::Normal;
  QList<ItemId> itemIds;
};

struct LayerStackState {
  QList<LayerState> layers; ///< bottom to top
  int activeIndex = 0;
};

class LayerManager : public QObject {
  Q_OBJECT

public:
  explicit LayerManager(QGraphicsScene *scene, QObject *parent = nullptr);
  ~LayerManager() override;

  /**
   * @brief Set the ItemStore used for ID-based operations
   * @param store The ItemStore to use
   */
  void setItemStore(ItemStore *store);

  /**
   * @brief Set the SceneController for safe deletion operations
   * @param controller The SceneController to use
   */
  void setSceneController(SceneController *controller) {
    sceneController_ = controller;
  }

  /**
   * @brief Create a new layer
   * @param name The layer name
   * @param type The layer type
   * @return Pointer to the new layer
   */
  Layer *createLayer(const QString &name = "New Layer",
                     Layer::Type type = Layer::Type::Vector);

  /**
   * @brief Delete a layer by index
   * @param index The layer index
   * @param keepItemsForUndo Park the layer's items instead of destroying
   *        them, so restoreState() + ItemStore::restoreItem() can bring the
   *        layer back.
   * @return true if successfully deleted
   */
  bool deleteLayer(int index, bool keepItemsForUndo = false);

  /**
   * @brief Delete a layer by ID
   * @param id The layer UUID
   * @return true if successfully deleted
   */
  bool deleteLayer(const QUuid &id);

  /**
   * @brief Get a layer by index
   * @param index The layer index
   * @return Pointer to the layer, or nullptr
   */
  Layer *layer(int index) const;

  /**
   * @brief Get a layer by ID
   * @param id The layer UUID
   * @return Pointer to the layer, or nullptr
   */
  Layer *layer(const QUuid &id) const;

  /**
   * @brief Get the active (selected) layer
   * @return Pointer to the active layer
   */
  Layer *activeLayer() const;

  /**
   * @brief Set the active layer by index
   * @param index The layer index
   */
  void setActiveLayer(int index);

  /**
   * @brief Set the active layer by ID
   * @param id The layer UUID
   */
  void setActiveLayer(const QUuid &id);

  /**
   * @brief Get the index of the active layer
   * @return The active layer index, or -1
   */
  int activeLayerIndex() const;

  /**
   * @brief Get the total number of layers
   * @return Layer count
   */
  int layerCount() const { return static_cast<int>(layers_.size()); }

  /**
   * @brief Move a layer up in the stack
   * @param index Current layer index
   * @return true if moved successfully
   */
  bool moveLayerUp(int index);

  /**
   * @brief Move a layer down in the stack
   * @param index Current layer index
   * @return true if moved successfully
   */
  bool moveLayerDown(int index);

  /// Move the layer at @p from so that it ends up at index @p to.
  bool moveLayer(int from, int to);

  /**
   * @brief Move items (possibly across layers) into one layer.
   * @param ids Items to move, bottom-most first; their order is kept.
   * @param layerId Destination layer.
   * @param index Stack position in the destination, counted without the
   *        moved items.
   * @return true if anything changed
   */
  bool moveItemsToLayer(const QList<ItemId> &ids, const QUuid &layerId,
                        int index);

  /**
   * @brief Move an item one position up (higher z-order) within its layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemUp(const ItemId &id);

  /**
   * @brief Move an item one position down (lower z-order) within its layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemDown(const ItemId &id);

  /**
   * @brief Move an item to the top (highest z-order) within its layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemToTop(const ItemId &id);

  /**
   * @brief Move an item to the bottom (lowest z-order) within its layer
   * @param id The ItemId of the item to move
   * @return true if the item was moved
   */
  bool moveItemToBottom(const ItemId &id);

  /**
   * @brief Move an item to a specific index within its layer
   * @param id The ItemId of the item to move
   * @param newIndex The target index
   * @return true if the item was moved
   */
  bool reorderItem(const ItemId &id, int newIndex);

  /**
   * @brief Find which layer contains a specific item by ItemId
   * @param id The ItemId to search for
   * @return Pointer to the containing layer, or nullptr
   */
  Layer *findLayerForItem(const ItemId &id) const;

  /**
   * @brief Find which layer contains a specific item
   * @param item The graphics item
   * @return Pointer to the containing layer, or nullptr
   */
  Layer *findLayerForItem(QGraphicsItem *item) const;

  /**
   * @brief Add an item to the active layer
   * @param item The item to add
   */
  void addItemToActiveLayer(QGraphicsItem *item);

  /**
   * @brief Z distance between consecutive layers. Items take
   *        layerIndex * kLayerZSpacing + their index within the layer, which
   *        keeps every layer's content below tool overlays (z >= 1e8).
   */
  static constexpr qreal kLayerZSpacing = 100000.0;

  /**
   * @brief Re-assign every item's z-value from its layer and position
   *        (after bulk changes such as loading a project or ungrouping).
   */
  void updateLayerZOrder();

  /**
   * @brief Whether moving the objects down would change how they look, so
   *        that mergeDown() has to turn both layers into one picture.
   */
  bool mergeDownNeedsPicture(int index) const;

  /**
   * @brief Merge a layer into the layer below it, keeping its appearance
   * @param index The layer to merge (not the bottom one)
   * @return true if merged
   *
   * Objects are moved and stay editable where that looks the same. When the
   * upper layer has its own opacity or blend mode and there is something
   * underneath to mix with, both become a single picture instead.
   */
  bool mergeDown(int index);

  /**
   * @brief Merge selected items within a layer into a QGraphicsItemGroup
   * @param ids The ItemIds of items to merge (must all be in the same layer)
   * @return The ItemId of the new group, or invalid ItemId if failed
   */
  ItemId mergeItems(const QList<ItemId> &ids);

  /**
   * @brief Flatten all layers into one
   * @return Pointer to the resulting layer
   */
  Layer *flattenAll();

  /**
   * @brief Duplicate a layer
   * @param index The layer index to duplicate
   * @return Pointer to the new layer, or nullptr
   */
  Layer *duplicateLayer(int index);

  /**
   * @brief Clear all layers
   */
  void clear();

  /// Announce that @p layer's name, visibility, lock, opacity or blend mode
  /// was changed from outside (Layer itself is not a QObject).
  void notifyLayerChanged(Layer *layer) { emit layerChanged(layer); }

  /// Snapshot of the layer stack (see LayerState).
  LayerStackState captureState() const;
  /**
   * @brief Rebuild the layer stack from @p state: layers are reused by id,
   * recreated or removed, and every item goes back to its layer and position.
   * Items themselves are not created or deleted.
   *
   * @param from When undoing or redoing an edit, the state that edit left
   *        behind. Properties (and the active layer) that are equal in
   *        @p from and @p state were not changed by the edit and keep their
   *        current value, so later renames, hiding or locking survive.
   *
   * A layer that still holds items the state knows nothing about is kept.
   */
  void restoreState(const LayerStackState &state,
                    const LayerStackState *from = nullptr);

signals:
  /**
   * @brief Emitted when a layer is added
   * @param layer Pointer to the new layer
   */
  void layerAdded(Layer *layer);

  /**
   * @brief Emitted when a layer is about to be removed
   * @param layer Pointer to the layer being removed
   */
  void layerRemoved(Layer *layer);

  /**
   * @brief Emitted when the active layer changes
   * @param layer Pointer to the new active layer
   */
  void activeLayerChanged(Layer *layer);

  /**
   * @brief Emitted when a layer's properties change
   * @param layer Pointer to the modified layer
   */
  void layerChanged(Layer *layer);

  /**
   * @brief Emitted when layer order changes
   */
  void layerOrderChanged();

  /**
   * @brief Emitted when item order within a layer changes
   */
  void itemOrderChanged();

  /**
   * @brief Emitted (once per event loop turn) after items were added to,
   * removed from or moved within any layer.
   */
  void layerContentsChanged();

private:
  std::unique_ptr<Layer> makeLayer(const QString &name, Layer::Type type);
  void scheduleContentsChanged();
  /// Replace both layers' objects by one picture of @p source over @p target.
  bool mergeIntoPicture(Layer &source, Layer &target);
  bool contentsChangePending_ = false;

  QGraphicsScene *scene_;
  ItemStore *itemStore_;
  SceneController *sceneController_;
  std::vector<std::unique_ptr<Layer>> layers_;
  int activeLayerIndex_;
};

#endif // LAYER_H
