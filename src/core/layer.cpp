/**
 * @file layer.cpp
 * @brief Implementation of the Layer system.
 */
#include "layer.h"
#include "../widgets/electronics_elements.h"
#include "../widgets/item_painting.h"
#include "../widgets/wire_item.h"
#include "app_constants.h"
#include "item_store.h"
#include "project_serializer.h"
#include "scene_controller.h"
#include <QGraphicsItemGroup>
#include <QHash>
#include <QPainter>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace {
// Keys for QGraphicsItem::data() (0 is the per-item lock).
constexpr int kRemovedIndexKey = 0x4c5949; // "LYI"
constexpr int kRestoreIndexKey = 0x4c5952; // "LYR"

void collectTree(const QGraphicsItem *item, QSet<const QGraphicsItem *> &out) {
  out.insert(item);
  for (const QGraphicsItem *child : item->childItems())
    collectTree(child, out);
}

// Pair up every item of a tree with its counterpart in a copy of that tree.
void mapTree(const QGraphicsItem *original, QGraphicsItem *copy,
             QHash<const QGraphicsItem *, QGraphicsItem *> &map) {
  map.insert(original, copy);
  const auto originals = original->childItems();
  const auto copies = copy->childItems();
  if (originals.size() != copies.size())
    return;
  for (int i = 0; i < originals.size(); ++i)
    mapTree(originals.at(i), copies.at(i), map);
}
} // namespace

int Layer::removedFromIndex(const QGraphicsItem *item) {
  const QVariant index = item ? item->data(kRemovedIndexKey) : QVariant();
  return index.isValid() ? index.toInt() : -1;
}

void Layer::setRestoreIndex(QGraphicsItem *item, int index) {
  if (item && index >= 0)
    item->setData(kRestoreIndexKey, index);
}

void Layer::insertId(const ItemId &id, QGraphicsItem *item) {
  int at = itemIds_.size();
  if (item) {
    const QVariant hint = item->data(kRestoreIndexKey);
    if (hint.isValid()) {
      at = qBound(0, hint.toInt(), at);
      item->setData(kRestoreIndexKey, QVariant());
    }
  }
  itemIds_.insert(at, id);
  notifyChanged();
}

// Layer implementation
Layer::Layer(const QString &name, Type type)
    : id_(QUuid::createUuid()), name_(name), type_(type), visible_(true),
      locked_(false), opacity_(1.0), blendMode_(BlendMode::Normal),
      itemStore_(nullptr) {}

Layer::~Layer() = default;

Layer::Layer(Layer &&other) noexcept
    : id_(other.id_), name_(std::move(other.name_)), type_(other.type_),
      visible_(other.visible_), locked_(other.locked_),
      opacity_(other.opacity_), blendMode_(other.blendMode_),
      itemIds_(std::move(other.itemIds_)), itemStore_(other.itemStore_),
      changed_(std::move(other.changed_)) {}

Layer &Layer::operator=(Layer &&other) noexcept {
  if (this != &other) {
    id_ = other.id_;
    name_ = std::move(other.name_);
    type_ = other.type_;
    visible_ = other.visible_;
    locked_ = other.locked_;
    opacity_ = other.opacity_;
    blendMode_ = other.blendMode_;
    itemIds_ = std::move(other.itemIds_);
    itemStore_ = other.itemStore_;
    changed_ = std::move(other.changed_);
  }
  return *this;
}

void Layer::setVisible(bool visible) {
  if (visible_ != visible) {
    visible_ = visible;
    updateItemsVisibility();
  }
}

void Layer::setLocked(bool locked) {
  if (locked_ == locked) {
    return;
  }
  locked_ = locked;
  if (!itemStore_) {
    return;
  }
  for (const ItemId &id : itemIds_) {
    applyLockToItem(itemStore_->item(id));
  }
}

void Layer::applyLockToItem(QGraphicsItem *item) const {
  if (!item) {
    return;
  }
  if (locked_) {
    item->setSelected(false);
    item->setFlag(QGraphicsItem::ItemIsSelectable, false);
    item->setFlag(QGraphicsItem::ItemIsMovable, false);
  } else if (item->data(0).toString() != QLatin1String("locked")) {
    // Individually locked items stay locked when their layer is unlocked.
    item->setFlag(QGraphicsItem::ItemIsSelectable, true);
    item->setFlag(QGraphicsItem::ItemIsMovable, true);
  }
}

qreal Layer::ownOpacity(const QGraphicsItem *item) {
  const QVariant own =
      item ? item->data(AppConstants::ItemOpacityDataKey) : QVariant();
  return own.isValid() ? qBound(0.0, own.toDouble(), 1.0) : 1.0;
}

void Layer::setOpacity(qreal opacity) {
  opacity_ = qBound(0.0, opacity, 1.0);
  updateItemsOpacity();
}

QPainter::CompositionMode Layer::toCompositionMode(BlendMode mode) {
  switch (mode) {
  case BlendMode::Multiply:
    return QPainter::CompositionMode_Multiply;
  case BlendMode::Screen:
    return QPainter::CompositionMode_Screen;
  case BlendMode::Overlay:
    return QPainter::CompositionMode_Overlay;
  case BlendMode::Darken:
    return QPainter::CompositionMode_Darken;
  case BlendMode::Lighten:
    return QPainter::CompositionMode_Lighten;
  case BlendMode::ColorDodge:
    return QPainter::CompositionMode_ColorDodge;
  case BlendMode::ColorBurn:
    return QPainter::CompositionMode_ColorBurn;
  case BlendMode::HardLight:
    return QPainter::CompositionMode_HardLight;
  case BlendMode::SoftLight:
    return QPainter::CompositionMode_SoftLight;
  case BlendMode::Difference:
    return QPainter::CompositionMode_Difference;
  case BlendMode::Exclusion:
    return QPainter::CompositionMode_Exclusion;
  case BlendMode::Normal:
  default:
    return QPainter::CompositionMode_SourceOver;
  }
}

void Layer::addItem(QGraphicsItem *item) {
  if (!item) {
    return;
  }

  // Must have ItemStore to add items safely
  if (!itemStore_) {
    return;
  }

  ItemId id = itemStore_->idForItem(item);
  if (id.isValid() && !itemIds_.contains(id)) {
    insertId(id, item);
    item->setVisible(visible_);
    item->setOpacity(opacity_ * ownOpacity(item));
    // Also when unlocked: an item coming from a locked layer (merge,
    // flatten, undo) must become selectable again.
    applyLockToItem(item);
  }
}

void Layer::addItem(const ItemId &id, ItemStore *store) {
  if (!id.isValid()) {
    return;
  }

  QGraphicsItem *item = store ? store->item(id) : nullptr;
  if (!itemIds_.contains(id)) {
    insertId(id, item);
  }

  // Apply layer properties to item
  if (item) {
    item->setVisible(visible_);
    item->setOpacity(opacity_ * ownOpacity(item));
    // Also when unlocked: an item coming from a locked layer (merge,
    // flatten, undo) must become selectable again.
    applyLockToItem(item);
  }
}

bool Layer::removeItem(QGraphicsItem *item) {
  if (!item || !itemStore_) {
    return false;
  }

  ItemId id = itemStore_->idForItem(item);
  if (id.isValid()) {
    const int index = itemIds_.indexOf(id);
    if (index >= 0) {
      item->setData(kRemovedIndexKey, index);
      return removeItem(id);
    }
  }
  return false;
}

bool Layer::removeItem(const ItemId &id) {
  if (!itemIds_.removeOne(id))
    return false;
  notifyChanged();
  return true;
}

bool Layer::moveItemUp(const ItemId &id) {
  int idx = itemIds_.indexOf(id);
  if (idx < 0 || idx >= itemIds_.size() - 1) {
    return false;
  }
  itemIds_.swapItemsAt(idx, idx + 1);
  notifyChanged();
  return true;
}

bool Layer::moveItemDown(const ItemId &id) {
  int idx = itemIds_.indexOf(id);
  if (idx <= 0) {
    return false;
  }
  itemIds_.swapItemsAt(idx, idx - 1);
  notifyChanged();
  return true;
}

bool Layer::moveItemToTop(const ItemId &id) {
  int idx = itemIds_.indexOf(id);
  if (idx < 0 || idx == itemIds_.size() - 1) {
    return false;
  }
  itemIds_.removeAt(idx);
  itemIds_.append(id);
  notifyChanged();
  return true;
}

bool Layer::moveItemToBottom(const ItemId &id) {
  int idx = itemIds_.indexOf(id);
  if (idx <= 0) {
    return false;
  }
  itemIds_.removeAt(idx);
  itemIds_.prepend(id);
  notifyChanged();
  return true;
}

bool Layer::moveItem(int fromIndex, int toIndex) {
  if (fromIndex < 0 || fromIndex >= itemIds_.size() || toIndex < 0 ||
      toIndex >= itemIds_.size() || fromIndex == toIndex) {
    return false;
  }
  ItemId id = itemIds_.takeAt(fromIndex);
  itemIds_.insert(toIndex, id);
  notifyChanged();
  return true;
}

int Layer::indexOfItem(const ItemId &id) const { return itemIds_.indexOf(id); }

QList<QGraphicsItem *> Layer::items() const {
  QList<QGraphicsItem *> result;
  if (!itemStore_) {
    return result;
  }

  for (const ItemId &id : itemIds_) {
    if (QGraphicsItem *item = itemStore_->item(id)) {
      result.append(item);
    }
  }
  return result;
}

bool Layer::containsItem(QGraphicsItem *item) const {
  if (!item || !itemStore_) {
    return false;
  }

  ItemId id = itemStore_->idForItem(item);
  return id.isValid() && itemIds_.contains(id);
}

bool Layer::containsItem(const ItemId &id) const {
  return itemIds_.contains(id);
}

void Layer::clear() {
  itemIds_.clear();
  notifyChanged();
}

void Layer::updateItemsVisibility() {
  if (!itemStore_) {
    return;
  }

  for (int i = itemIds_.size() - 1; i >= 0; --i) {
    const ItemId &id = itemIds_[i];
    QGraphicsItem *item = itemStore_->item(id);
    if (!item) {
      // Item was deleted, remove stale ID
      itemIds_.removeAt(i);
      continue;
    }
    item->setVisible(visible_);
  }
}

void Layer::updateItemsOpacity() {
  if (!itemStore_) {
    return;
  }

  for (int i = itemIds_.size() - 1; i >= 0; --i) {
    const ItemId &id = itemIds_[i];
    QGraphicsItem *item = itemStore_->item(id);
    if (!item) {
      // Item was deleted, remove stale ID
      itemIds_.removeAt(i);
      continue;
    }
    item->setOpacity(opacity_ * ownOpacity(item));
  }
}

// LayerManager implementation
LayerManager::LayerManager(QGraphicsScene *scene, QObject *parent)
    : QObject(parent), scene_(scene), itemStore_(nullptr),
      sceneController_(nullptr), activeLayerIndex_(-1) {
  // Create default layer
  createLayer("Background", Layer::Type::Vector);
}

LayerManager::~LayerManager() = default;

std::unique_ptr<Layer> LayerManager::makeLayer(const QString &name,
                                               Layer::Type type) {
  auto layer = std::make_unique<Layer>(name, type);
  if (itemStore_) {
    layer->setItemStore(itemStore_);
  }
  layer->setChangeCallback([this]() { scheduleContentsChanged(); });
  return layer;
}

void LayerManager::scheduleContentsChanged() {
  if (contentsChangePending_)
    return;
  contentsChangePending_ = true;
  QMetaObject::invokeMethod(
      this,
      [this]() {
        contentsChangePending_ = false;
        // Close the z gaps removals leave behind, or the next item added
        // on top of the list would draw underneath older ones.
        updateLayerZOrder();
        emit layerContentsChanged();
      },
      Qt::QueuedConnection);
}

Layer *LayerManager::createLayer(const QString &name, Layer::Type type) {
  auto layer = makeLayer(name, type);
  Layer *ptr = layer.get();
  layers_.push_back(std::move(layer));

  // Set as active if first layer
  if (activeLayerIndex_ < 0) {
    activeLayerIndex_ = 0;
  }

  updateLayerZOrder();
  emit layerAdded(ptr);
  return ptr;
}

void LayerManager::setItemStore(ItemStore *store) {
  if (itemStore_) {
    disconnect(itemStore_, nullptr, this, nullptr);
  }
  itemStore_ = store;
  for (auto &layer : layers_) {
    if (layer) {
      layer->setItemStore(store);
    }
  }

  // Connect to itemAboutToBeDeleted to remove stale ItemIds from layers
  if (store) {
    connect(store, &ItemStore::itemAboutToBeDeleted, this,
            [this](const ItemId &id) {
              for (auto &layer : layers_) {
                if (layer) {
                  layer->removeItem(id);
                }
              }
            });
  }
}

bool LayerManager::deleteLayer(int index, bool keepItemsForUndo) {
  if (index < 0 || index >= static_cast<int>(layers_.size())) {
    return false;
  }

  // Don't delete the last layer
  if (layers_.size() <= 1) {
    return false;
  }

  Layer *layer = layers_[index].get();
  emit layerRemoved(layer);

  // Remove items from scene and delete them via controller/store
  QList<ItemId> ids = layer->itemIds();
  // Wires on other layers must go with the elements they connect, or they
  // stay behind attached to nothing (and are dropped on the next reload).
  if (itemStore_) {
    QSet<const QGraphicsItem *> doomed;
    for (const QGraphicsItem *item : layer->items())
      collectTree(item, doomed);
    for (const auto &other : layers_) {
      if (other.get() == layer)
        continue;
      for (const ItemId &id : other->itemIds()) {
        auto *wire = dynamic_cast<WireItem *>(itemStore_->item(id));
        if (wire && (doomed.contains(wire->sourceElement()) ||
                     doomed.contains(wire->destElement())))
          ids.append(id);
      }
    }
  }
  if (sceneController_) {
    for (const ItemId &id : ids) {
      sceneController_->removeItem(id, keepItemsForUndo);
    }
  } else if (itemStore_) {
    for (const ItemId &id : ids) {
      itemStore_->scheduleDelete(id, keepItemsForUndo);
    }
    if (!keepItemsForUndo)
      itemStore_->flushDeletions();
  } else {
    for (auto *item : layer->items()) {
      if (item && item->scene() == scene_) {
        scene_->removeItem(item);
        delete item;
      }
    }
  }

  layers_.erase(layers_.begin() + index);

  // Keep the same layer active when one below it disappears; otherwise the
  // next drawing would silently land on a different layer.
  if (index < activeLayerIndex_) {
    --activeLayerIndex_;
  } else if (activeLayerIndex_ >= static_cast<int>(layers_.size())) {
    activeLayerIndex_ = static_cast<int>(layers_.size()) - 1;
  }

  updateLayerZOrder();
  emit activeLayerChanged(activeLayer());
  return true;
}

bool LayerManager::deleteLayer(const QUuid &id) {
  for (size_t i = 0; i < layers_.size(); ++i) {
    if (layers_[i]->id() == id) {
      return deleteLayer(static_cast<int>(i));
    }
  }
  return false;
}

Layer *LayerManager::layer(int index) const {
  if (index < 0 || index >= static_cast<int>(layers_.size())) {
    return nullptr;
  }
  return layers_[index].get();
}

Layer *LayerManager::layer(const QUuid &id) const {
  for (const auto &layer : layers_) {
    if (layer->id() == id) {
      return layer.get();
    }
  }
  return nullptr;
}

Layer *LayerManager::activeLayer() const { return layer(activeLayerIndex_); }

void LayerManager::setActiveLayer(int index) {
  if (index >= 0 && index < static_cast<int>(layers_.size())) {
    activeLayerIndex_ = index;
    emit activeLayerChanged(activeLayer());
  }
}

void LayerManager::setActiveLayer(const QUuid &id) {
  for (size_t i = 0; i < layers_.size(); ++i) {
    if (layers_[i]->id() == id) {
      setActiveLayer(static_cast<int>(i));
      return;
    }
  }
}

int LayerManager::activeLayerIndex() const { return activeLayerIndex_; }

bool LayerManager::moveLayerUp(int index) {
  if (index <= 0 || index >= static_cast<int>(layers_.size())) {
    return false;
  }

  std::swap(layers_[index], layers_[index - 1]);

  // Adjust active layer index if needed
  if (activeLayerIndex_ == index) {
    activeLayerIndex_ = index - 1;
  } else if (activeLayerIndex_ == index - 1) {
    activeLayerIndex_ = index;
  }

  updateLayerZOrder();
  emit layerOrderChanged();
  return true;
}

bool LayerManager::moveLayerDown(int index) {
  if (index < 0 || index >= static_cast<int>(layers_.size()) - 1) {
    return false;
  }

  std::swap(layers_[index], layers_[index + 1]);

  // Adjust active layer index if needed
  if (activeLayerIndex_ == index) {
    activeLayerIndex_ = index + 1;
  } else if (activeLayerIndex_ == index + 1) {
    activeLayerIndex_ = index;
  }

  updateLayerZOrder();
  emit layerOrderChanged();
  return true;
}

Layer *LayerManager::findLayerForItem(QGraphicsItem *item) const {
  if (itemStore_) {
    ItemId id = itemStore_->idForItem(item);
    if (id.isValid()) {
      return findLayerForItem(id);
    }
  }
  for (const auto &layer : layers_) {
    if (layer->containsItem(item)) {
      return layer.get();
    }
  }
  return nullptr;
}

Layer *LayerManager::findLayerForItem(const ItemId &id) const {
  if (id.isValid()) {
    for (const auto &layer : layers_) {
      if (layer && layer->containsItem(id)) {
        return layer.get();
      }
    }
  }
  return nullptr;
}

bool LayerManager::moveItemUp(const ItemId &id) {
  Layer *layer = findLayerForItem(id);
  if (!layer || !layer->moveItemUp(id)) {
    return false;
  }
  updateLayerZOrder();
  emit itemOrderChanged();
  return true;
}

bool LayerManager::moveItemDown(const ItemId &id) {
  Layer *layer = findLayerForItem(id);
  if (!layer || !layer->moveItemDown(id)) {
    return false;
  }
  updateLayerZOrder();
  emit itemOrderChanged();
  return true;
}

bool LayerManager::moveItemToTop(const ItemId &id) {
  Layer *layer = findLayerForItem(id);
  if (!layer || !layer->moveItemToTop(id)) {
    return false;
  }
  updateLayerZOrder();
  emit itemOrderChanged();
  return true;
}

bool LayerManager::moveItemToBottom(const ItemId &id) {
  Layer *layer = findLayerForItem(id);
  if (!layer || !layer->moveItemToBottom(id)) {
    return false;
  }
  updateLayerZOrder();
  emit itemOrderChanged();
  return true;
}

bool LayerManager::reorderItem(const ItemId &id, int newIndex) {
  Layer *layer = findLayerForItem(id);
  if (!layer) {
    return false;
  }
  int oldIndex = layer->indexOfItem(id);
  if (oldIndex < 0 || !layer->moveItem(oldIndex, newIndex)) {
    return false;
  }
  updateLayerZOrder();
  emit itemOrderChanged();
  return true;
}

void LayerManager::addItemToActiveLayer(QGraphicsItem *item) {
  Layer *active = activeLayer();
  if (active && item) {
    ItemId id = itemStore_ ? itemStore_->idForItem(item) : ItemId();
    if (id.isValid()) {
      active->addItem(id, itemStore_);
    } else {
      active->addItem(item);
    }
    // Stack the new item on top of its own layer (and so above lower layers
    // and below higher ones) instead of leaving it at z = 0.
    const int position = id.isValid() ? active->itemIds().indexOf(id)
                                      : active->itemIds().size() - 1;
    const qreal z = static_cast<qreal>(activeLayerIndex_) * kLayerZSpacing +
                    static_cast<qreal>(qMax(0, position));
    item->setZValue(z);
    // Deleting items leaves gaps in the z-values below: renumber when the
    // item listed underneath would still draw over this one.
    if (position > 0 && itemStore_) {
      QGraphicsItem *below =
          itemStore_->item(active->itemIds().at(position - 1));
      if (below && below->zValue() >= z)
        updateLayerZOrder();
    }
  }
}

bool LayerManager::moveLayer(int from, int to) {
  const int count = static_cast<int>(layers_.size());
  if (from < 0 || from >= count || to < 0 || to >= count || from == to)
    return false;
  const Layer *active = activeLayer();
  std::unique_ptr<Layer> moved = std::move(layers_[from]);
  layers_.erase(layers_.begin() + from);
  layers_.insert(layers_.begin() + to, std::move(moved));
  for (int i = 0; i < count; ++i)
    if (layers_[i].get() == active)
      activeLayerIndex_ = i;
  updateLayerZOrder();
  emit layerOrderChanged();
  return true;
}

bool LayerManager::moveItemsToLayer(const QList<ItemId> &ids,
                                    const QUuid &layerId, int index) {
  Layer *target = layer(layerId);
  if (!target)
    return false;
  QList<QList<ItemId>> before;
  for (const auto &l : layers_)
    before.append(l->itemIds());

  QList<ItemId> moving;
  for (const ItemId &id : ids) {
    if (moving.contains(id))
      continue;
    if (Layer *source = findLayerForItem(id)) {
      source->removeItem(id);
      moving.append(id);
    }
  }
  index = qBound(0, index, target->itemCount());
  for (const ItemId &id : moving) {
    target->addItem(id, itemStore_);
    target->moveItem(target->indexOfItem(id), index++);
  }

  bool changed = false;
  for (size_t i = 0; i < layers_.size(); ++i)
    changed =
        changed || layers_[i]->itemIds() != before.at(static_cast<int>(i));
  if (!changed)
    return false;
  updateLayerZOrder();
  emit itemOrderChanged();
  return true;
}

bool LayerManager::mergeDownNeedsPicture(int index) const {
  if (index <= 0 || index >= static_cast<int>(layers_.size())) {
    return false;
  }
  const Layer &source = *layers_[index];
  const Layer &target = *layers_[index - 1];
  // With nothing to mix with, one layer's settings describe the result.
  if (source.items().isEmpty() || target.items().isEmpty()) {
    return false;
  }
  return source.blendMode() != Layer::BlendMode::Normal ||
         !qFuzzyCompare(1.0 + source.opacity(), 1.0 + target.opacity());
}

bool LayerManager::mergeDown(int index) {
  if (index <= 0 || index >= static_cast<int>(layers_.size())) {
    return false;
  }

  Layer *source = layers_[index].get();
  Layer *target = layers_[index - 1].get();

  if (mergeDownNeedsPicture(index) && itemStore_ && scene_) {
    if (!mergeIntoPicture(*source, *target)) {
      return false;
    }
  } else {
    // Onto an empty layer the objects keep the look of the one they had.
    if (target->items().isEmpty() && !source->items().isEmpty()) {
      target->setOpacity(source->opacity());
      target->setBlendMode(source->blendMode());
    }
    // Move all items from source to target
    for (const ItemId &id : source->itemIds()) {
      target->addItem(id, itemStore_);
    }
  }
  source->clear();

  // Delete the source layer
  if (!deleteLayer(index))
    return false;
  // The merged result is the layer below: make it the active one.
  setActiveLayer(index - 1);
  updateLayerZOrder();
  return true;
}

bool LayerManager::mergeIntoPicture(Layer &source, Layer &target) {
  const QList<QGraphicsItem *> lower = target.items();
  const QList<QGraphicsItem *> upper = source.items();

  QRectF bounds;
  bool hasPixels = false;
  for (const QList<QGraphicsItem *> &items : {lower, upper}) {
    for (QGraphicsItem *item : items) {
      bounds |= item->mapRectToScene(item->boundingRect() |
                                     item->childrenBoundingRect());
      hasPixels |= dynamic_cast<QGraphicsPixmapItem *>(item) != nullptr;
    }
  }
  const QRect area = bounds.toAlignedRect();
  if (area.isEmpty()) {
    return false;
  }
  // Shapes and writing are drawn finer than the canvas so that they stay
  // sharp when zoomed; pictures are kept pixel for pixel.
  constexpr double kMaxPixels = 32e6;
  const double scale = qMin(
      hasPixels ? 1.0 : 2.0,
      std::sqrt(kMaxPixels / (double(area.width()) * double(area.height()))));
  const QSize size(qMax(1, int(std::ceil(area.width() * scale))),
                   qMax(1, int(std::ceil(area.height() * scale))));

  auto paintLayer = [&](const QList<QGraphicsItem *> &items) {
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                           QPainter::SmoothPixmapTransform);
    painter.scale(scale, scale);
    painter.translate(-area.topLeft());
    const QTransform base = painter.worldTransform();
    for (QGraphicsItem *item : items) {
      paintItemTree(&painter, item, base, /*paintSelection=*/false);
    }
    return image;
  };
  QImage picture = paintLayer(lower);
  if (picture.isNull()) {
    return false;
  }
  {
    const QImage above = paintLayer(upper);
    if (above.isNull()) {
      return false;
    }
    QPainter painter(&picture);
    painter.setCompositionMode(Layer::toCompositionMode(source.blendMode()));
    painter.drawImage(0, 0, above);
  }

  // The old objects leave the drawing but stay available for undo.
  const QList<ItemId> old = target.itemIds() + source.itemIds();
  target.clear();
  source.clear();
  for (const ItemId &id : old) {
    itemStore_->scheduleDelete(id, true);
  }

  auto *item = new QGraphicsPixmapItem(QPixmap::fromImage(picture));
  item->setTransformationMode(Qt::SmoothTransformation);
  item->setPos(area.topLeft());
  item->setTransform(QTransform::fromScale(1.0 / scale, 1.0 / scale));
  item->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
  scene_->addItem(item);
  const ItemId id = itemStore_->registerItem(item);
  // The opacity of both layers is in the pixels now; the blend mode of the
  // lower layer still applies to the whole.
  target.setOpacity(1.0);
  target.addItem(id, itemStore_);
  return true;
}

ItemId LayerManager::mergeItems(const QList<ItemId> &ids) {
  if (ids.size() < 2 || !itemStore_ || !scene_) {
    return ItemId();
  }

  // All items must be in the same layer
  Layer *layer = findLayerForItem(ids.first());
  if (!layer) {
    return ItemId();
  }

  for (const ItemId &id : ids) {
    if (findLayerForItem(id) != layer) {
      return ItemId();
    }
  }

  // Resolve to QGraphicsItems
  QList<QGraphicsItem *> items;
  for (const ItemId &id : ids) {
    QGraphicsItem *item = itemStore_->item(id);
    if (!item) {
      return ItemId();
    }
    items.append(item);
  }

  // Create the group via scene
  QGraphicsItemGroup *group = scene_->createItemGroup(items);
  if (!group) {
    return ItemId();
  }

  // Make the group interactive
  group->setFlag(QGraphicsItem::ItemIsSelectable, true);
  group->setFlag(QGraphicsItem::ItemIsMovable, true);

  // Remove individual items from layer and unregister from ItemStore.
  // The items are not deleted — they become children of the group
  // via createItemGroup, which manages their lifetime.
  for (const ItemId &id : ids) {
    layer->removeItem(id);
    itemStore_->unregisterItem(id);
  }

  // Register the group with ItemStore and add to layer
  ItemId groupId = itemStore_->registerItem(group);
  layer->addItem(groupId, itemStore_);

  updateLayerZOrder();
  emit itemOrderChanged();

  return groupId;
}

Layer *LayerManager::flattenAll() {
  // Only visible layers are flattened, into the lowest visible one: hidden
  // content would otherwise suddenly appear (or everything would vanish
  // into a hidden bottom layer). Hidden layers are kept as they are.
  int targetIndex = -1;
  for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
    if (layers_[i]->isVisible()) {
      targetIndex = i;
      break;
    }
  }
  if (targetIndex < 0)
    return nullptr;
  Layer *target = layers_[targetIndex].get();

  // Bottom-up, so upper layers' items stay stacked above lower ones.
  QList<int> merged;
  for (int i = targetIndex + 1; i < static_cast<int>(layers_.size()); ++i) {
    Layer *layer = layers_[i].get();
    if (!layer->isVisible())
      continue;
    for (const ItemId &id : layer->itemIds())
      target->addItem(id, itemStore_);
    layer->clear();
    merged.append(i);
  }
  for (int k = merged.size() - 1; k >= 0; --k) {
    const int i = merged.at(k);
    emit layerRemoved(layers_[i].get());
    layers_.erase(layers_.begin() + i);
  }

  target->setName("Flattened");
  activeLayerIndex_ = 0;
  for (int i = 0; i < static_cast<int>(layers_.size()); ++i)
    if (layers_[i].get() == target)
      activeLayerIndex_ = i;

  updateLayerZOrder();
  emit layerOrderChanged();
  emit activeLayerChanged(activeLayer());

  return target;
}

Layer *LayerManager::duplicateLayer(int index) {
  if (index < 0 || index >= static_cast<int>(layers_.size())) {
    return nullptr;
  }

  Layer *source = layers_[index].get();
  QString newName = source->name() + " (Copy)";
  Layer *newLayer = createLayer(newName, source->type());

  if (newLayer) {
    newLayer->setVisible(source->isVisible());
    newLayer->setOpacity(source->opacity());
    newLayer->setBlendMode(source->blendMode());

    // Copy the items via the project format, which covers every savable
    // item type. Wires are rebuilt afterwards between the copied elements.
    if (itemStore_) {
      const QList<QGraphicsItem *> originals = source->items();
      QList<QGraphicsItem *> copies;
      QHash<const QGraphicsItem *, QGraphicsItem *> copyOf;
      for (QGraphicsItem *original : originals) {
        QGraphicsItem *copy = nullptr;
        if (original->type() != WireItem::Type)
          copy = ProjectSerializer::deserializeItem(
              ProjectSerializer::serializeItem(original));
        if (copy) {
          mapTree(original, copy, copyOf);
          // Routing wires needs the elements in the scene.
          itemStore_->registerItem(copy);
        }
        copies.append(copy);
      }
      for (int i = 0; i < originals.size(); ++i) {
        auto *wire = dynamic_cast<WireItem *>(originals.at(i));
        if (!wire)
          continue;
        // An end on another layer stays connected to that same element.
        auto end = [&copyOf](ElectronicsElementItem *element) {
          return dynamic_cast<ElectronicsElementItem *>(
              copyOf.value(element, element));
        };
        ElectronicsElementItem *from = end(wire->sourceElement());
        ElectronicsElementItem *to = end(wire->destElement());
        if (!from || !to)
          continue;
        auto *copy = new WireItem(from, wire->sourcePin(), to, wire->destPin());
        copy->setPen(wire->pen());
        copy->setData(0, wire->data(0));
        copy->setFlags(wire->flags());
        itemStore_->registerItem(copy);
        copy->updatePath();
        copies[i] = copy;
      }
      for (QGraphicsItem *copy : copies)
        if (copy)
          newLayer->addItem(itemStore_->idForItem(copy), itemStore_);
    }
    newLayer->setLocked(source->isLocked());

    // Place the copy directly above its source rather than on top.
    for (int i = layerCount() - 1; i > index + 1; --i) {
      moveLayerUp(i);
    }
    updateLayerZOrder();
  }

  return newLayer;
}

void LayerManager::clear() {
  // Block signals during clear to avoid re-entrancy issues
  bool wasBlocked = blockSignals(true);

  // Just clear the layer tracking - items should already be cleared by
  // sceneController or will be cleared separately. Don't try to remove items
  // here to avoid double-delete.
  layers_.clear();
  activeLayerIndex_ = -1;

  blockSignals(wasBlocked);

  // Recreate default layer (this will emit layerAdded)
  createLayer("Background", Layer::Type::Vector);
}

void LayerManager::updateLayerZOrder() {
  // Set Z-value based on layer order and item position within layer
  qreal zBase = 0.0;
  for (size_t i = 0; i < layers_.size(); ++i) {
    qreal layerZ = zBase + static_cast<qreal>(i) * kLayerZSpacing;
    const QList<ItemId> &ids = layers_[i]->itemIds();
    if (itemStore_) {
      for (int j = 0; j < ids.size(); ++j) {
        if (QGraphicsItem *item = itemStore_->item(ids[j])) {
          item->setZValue(layerZ + static_cast<qreal>(j));
        }
      }
    } else {
      QList<QGraphicsItem *> layerItems = layers_[i]->items();
      for (int j = 0; j < layerItems.size(); ++j) {
        if (layerItems[j] && layerItems[j]->scene()) {
          layerItems[j]->setZValue(layerZ + static_cast<qreal>(j));
        }
      }
    }
  }
}

LayerStackState LayerManager::captureState() const {
  LayerStackState state;
  state.activeIndex = activeLayerIndex_;
  for (const auto &layer : layers_) {
    LayerState ls;
    ls.id = layer->id();
    ls.name = layer->name();
    ls.type = layer->type();
    ls.visible = layer->isVisible();
    ls.locked = layer->isLocked();
    ls.opacity = layer->opacity();
    ls.blendMode = layer->blendMode();
    ls.itemIds = layer->itemIds();
    state.layers.append(ls);
  }
  return state;
}

void LayerManager::restoreState(const LayerStackState &state,
                                const LayerStackState *from) {
  if (state.layers.isEmpty())
    return;
  auto isLive = [this](const ItemId &id) {
    return !itemStore_ || itemStore_->contains(id);
  };
  auto idAt = [](const LayerStackState &s) {
    return s.layers.isEmpty()
               ? QUuid()
               : s.layers
                     .at(qBound(0, s.activeIndex,
                                static_cast<int>(s.layers.size()) - 1))
                     .id;
  };
  const QUuid currentActive = activeLayer() ? activeLayer()->id() : QUuid();
  // What each layer holds now, so that no live item ends up in no layer.
  QList<QPair<QUuid, QList<ItemId>>> placed;
  for (const auto &layer : layers_)
    placed.append({layer->id(), layer->itemIds()});

  std::vector<std::unique_ptr<Layer>> rebuilt;
  QList<Layer *> added;
  QSet<ItemId> covered;
  for (const LayerState &ls : state.layers) {
    std::unique_ptr<Layer> layer;
    for (auto &existing : layers_) {
      if (existing && existing->id() == ls.id) {
        layer = std::move(existing);
        break;
      }
    }
    LayerState wanted = ls;
    if (!layer) {
      layer = makeLayer(ls.name, ls.type);
      layer->setId(ls.id);
      added.append(layer.get());
    } else if (from) {
      for (const LayerState &base : from->layers) {
        if (base.id != ls.id)
          continue;
        // Unchanged by the edit being replayed: keep today's value.
        if (base.name == ls.name)
          wanted.name = layer->name();
        if (base.type == ls.type)
          wanted.type = layer->type();
        if (base.visible == ls.visible)
          wanted.visible = layer->isVisible();
        if (base.locked == ls.locked)
          wanted.locked = layer->isLocked();
        if (base.opacity == ls.opacity)
          wanted.opacity = layer->opacity();
        if (base.blendMode == ls.blendMode)
          wanted.blendMode = layer->blendMode();
      }
    }
    layer->clear();
    layer->setName(wanted.name);
    layer->setType(wanted.type);
    layer->setBlendMode(wanted.blendMode);
    // Properties first: addItem() applies them to each item.
    layer->setVisible(wanted.visible);
    layer->setLocked(wanted.locked);
    layer->setOpacity(wanted.opacity);
    for (const ItemId &id : ls.itemIds) {
      covered.insert(id);
      if (isLive(id))
        layer->addItem(id, itemStore_);
    }
    rebuilt.push_back(std::move(layer));
  }

  // Items the state does not mention (added by something that recorded no
  // history) stay in their layer, which is kept if need be.
  for (const auto &entry : placed) {
    Layer *home = nullptr;
    for (const ItemId &id : entry.second) {
      if (covered.contains(id) || !isLive(id))
        continue;
      for (const auto &layer : rebuilt)
        if (layer->id() == entry.first)
          home = layer.get();
      if (!home) {
        for (auto &leftover : layers_) {
          if (leftover && leftover->id() == entry.first) {
            leftover->clear();
            home = leftover.get();
            rebuilt.push_back(std::move(leftover));
            break;
          }
        }
      }
      if (home)
        home->addItem(id, itemStore_);
    }
  }

  QUuid active = idAt(state);
  const bool keepActive = from && idAt(*from) == active;

  std::vector<std::unique_ptr<Layer>> removed = std::move(layers_);
  layers_ = std::move(rebuilt);
  activeLayerIndex_ = 0;
  for (int i = 0; i < static_cast<int>(layers_.size()); ++i)
    if (layers_[i]->id() == active)
      activeLayerIndex_ = i;
  if (keepActive) {
    for (int i = 0; i < static_cast<int>(layers_.size()); ++i)
      if (layers_[i]->id() == currentActive)
        activeLayerIndex_ = i;
  }
  for (auto &leftover : removed) {
    if (leftover)
      emit layerRemoved(leftover.get());
  }
  for (Layer *layer : added)
    emit layerAdded(layer);
  updateLayerZOrder();
  emit layerOrderChanged();
  emit activeLayerChanged(activeLayer());
}
