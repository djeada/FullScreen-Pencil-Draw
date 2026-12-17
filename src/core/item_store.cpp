/**
 * @file item_store.cpp
 * @brief Implementation of the ItemStore class.
 */
#include "item_store.h"
#include "scene_utils.h"
#include <QCoreApplication>
#include <QList>
#include <QSet>
#include <algorithm>

namespace {
void collectDescendants(QGraphicsItem *item, QList<QGraphicsItem *> &out) {
  if (!item) {
    return;
  }
  const auto children = item->childItems();
  for (QGraphicsItem *child : children) {
    if (!child) {
      continue;
    }
    out.append(child);
    collectDescendants(child, out);
  }
}

bool hasAncestorInSet(QGraphicsItem *item, const QSet<QGraphicsItem *> &set) {
  for (QGraphicsItem *parent = item ? item->parentItem() : nullptr; parent;
       parent = parent->parentItem()) {
    if (set.contains(parent)) {
      return true;
    }
  }
  return false;
}
} // namespace

ItemStore::ItemStore(QGraphicsScene *scene, QObject *parent)
    : QObject(parent), scene_(scene) {}

ItemStore::~ItemStore() {
  // Clean up any remaining items in the deletion queue
  flushDeletions();

  // Clean up snapshot items (kept for potential undo)
  QSet<QGraphicsItem *> snapshotPtrs;
  for (const auto &pair : snapshotItems_) {
    snapshotPtrs.insert(pair.second);
  }
  // Decide what to delete before deleting anything: once a group is freed
  // its children are too, and asking a freed child for its parent is a
  // use-after-free.
  std::vector<QGraphicsItem *> roots;
  for (const auto &pair : snapshotItems_) {
    QGraphicsItem *item = pair.second;
    // Children die with a parent that is also tracked.
    if (item && !hasAncestorInSet(item, snapshotPtrs)) {
      roots.push_back(item);
    }
  }
  snapshotItems_.clear();
  for (QGraphicsItem *item : roots) {
    delete item;
  }
}

ItemId ItemStore::registerItem(QGraphicsItem *item) {
  return registerItem(item, ItemId());
}

ItemId ItemStore::registerItem(QGraphicsItem *item, const ItemId &preferredId) {
  if (!item) {
    return ItemId();
  }

  // Check if already registered
  auto reverseIt = reverseMap_.find(item);
  if (reverseIt != reverseMap_.end()) {
    if (scene_ && !item->scene()) {
      scene_->addItem(item);
    }
    return reverseIt->second;
  }

  bool preferredFree = preferredId.isValid() &&
                       items_.find(preferredId) == items_.end() &&
                       snapshotItems_.find(preferredId) == snapshotItems_.end();
  for (const auto &pending : deletionQueue_) {
    if (pending.first == preferredId)
      preferredFree = false;
  }
  ItemId id = preferredFree ? preferredId : ItemId::generate();

  // Add to maps
  items_[id] = item;
  reverseMap_[item] = id;

  // Add to scene if not already present
  if (scene_ && !item->scene()) {
    scene_->addItem(item);
  }

  emit itemRegistered(id);
  return id;
}

QGraphicsItem *ItemStore::unregisterItem(const ItemId &id) {
  if (!id.isValid()) {
    return nullptr;
  }

  auto it = items_.find(id);
  if (it == items_.end()) {
    return nullptr;
  }

  QGraphicsItem *item = it->second;
  items_.erase(it);
  reverseMap_.erase(item);

  return item;
}

QGraphicsItem *ItemStore::item(const ItemId &id) const {
  if (!id.isValid()) {
    return nullptr;
  }

  auto it = items_.find(id);
  if (it != items_.end()) {
    return it->second;
  }

  return nullptr;
}

QGraphicsItem *ItemStore::parkedItem(const ItemId &id) const {
  auto it = snapshotItems_.find(id);
  return it == snapshotItems_.end() ? nullptr : it->second;
}

bool ItemStore::contains(const ItemId &id) const {
  return id.isValid() && items_.find(id) != items_.end();
}

ItemId ItemStore::idForItem(QGraphicsItem *item) const {
  if (!item) {
    return ItemId();
  }

  auto it = reverseMap_.find(item);
  if (it != reverseMap_.end()) {
    return it->second;
  }

  return ItemId();
}

void ItemStore::scheduleDelete(const ItemId &id) { scheduleDelete(id, false); }

void ItemStore::scheduleDelete(const ItemId &id, bool keepSnapshot) {
  if (!id.isValid()) {
    return;
  }

  auto it = items_.find(id);
  if (it == items_.end()) {
    return;
  }

  QGraphicsItem *item = it->second;

  // Remove from scene FIRST, before any signal emissions that might trigger
  // paint
  if (item->scene()) {
    item->scene()->removeItem(item);
  }

  emit itemAboutToBeDeleted(id);

  // Also notify and remove any registered descendants to avoid stale pointers.
  QList<QGraphicsItem *> descendants;
  collectDescendants(item, descendants);
  if (!descendants.isEmpty()) {
    for (QGraphicsItem *child : descendants) {
      if (!child) {
        continue;
      }
      // Remove child from scene too
      if (child->scene()) {
        child->scene()->removeItem(child);
      }
      auto childIt = reverseMap_.find(child);
      if (childIt == reverseMap_.end()) {
        continue;
      }
      ItemId childId = childIt->second;
      emit itemAboutToBeDeleted(childId);
      items_.erase(childId);
      reverseMap_.erase(child);
      if (keepSnapshot) {
        snapshotItems_[childId] = child;
      }
    }
  }

  // Remove from active tracking
  items_.erase(it);
  reverseMap_.erase(item);

  if (keepSnapshot) {
    // Keep for potential undo
    snapshotItems_[id] = item;
  } else {
    // Schedule for permanent deletion
    deletionQueue_.emplace_back(id, item);
  }
}

void ItemStore::flushDeletions() {
  // Actually delete items in the queue
  QSet<QGraphicsItem *> queuedPtrs;
  for (const auto &pair : deletionQueue_) {
    queuedPtrs.insert(pair.second);
  }
  // Pick the roots first (see ~ItemStore): children of a queued parent are
  // freed with it and must not be inspected afterwards.
  std::vector<QGraphicsItem *> roots;
  for (const auto &pair : deletionQueue_) {
    QGraphicsItem *item = pair.second;
    if (item && !hasAncestorInSet(item, queuedPtrs)) {
      roots.push_back(item);
    }
  }
  deletionQueue_.clear();
  for (QGraphicsItem *item : roots) {
    // Always remove from ANY scene, not just our tracked scene
    if (item->scene()) {
      item->scene()->removeItem(item);
    }
    delete item;
  }
}

bool ItemStore::restoreItem(const ItemId &id) {
  if (!id.isValid()) {
    return false;
  }

  // Find in snapshot storage
  auto it = snapshotItems_.find(id);
  if (it == snapshotItems_.end()) {
    return false;
  }

  QGraphicsItem *item = it->second;
  snapshotItems_.erase(it);

  // Re-register the item
  items_[id] = item;
  reverseMap_[item] = id;

  // Add back to scene
  if (scene_ && !item->scene()) {
    addToScene(scene_, item);
  }

  // Re-register any descendants that were stored as snapshots
  QList<QGraphicsItem *> descendants;
  collectDescendants(item, descendants);
  if (!descendants.isEmpty()) {
    for (QGraphicsItem *child : descendants) {
      if (!child) {
        continue;
      }
      ItemId childId;
      auto snapIt = snapshotItems_.begin();
      while (snapIt != snapshotItems_.end()) {
        if (snapIt->second == child) {
          childId = snapIt->first;
          snapIt = snapshotItems_.erase(snapIt);
          break;
        }
        ++snapIt;
      }
      if (childId.isValid()) {
        items_[childId] = child;
        reverseMap_[child] = childId;
        emit itemRestored(childId);
      }
    }
  }

  emit itemRestored(id);
  return true;
}

void ItemStore::discardSnapshot(const ItemId &id) {
  auto it = snapshotItems_.find(id);
  if (it == snapshotItems_.end()) {
    return;
  }

  QGraphicsItem *item = it->second;
  if (item) {
    // A registered child parked under a parked group belongs to that group's
    // snapshot: when only the child's own history entry was evicted, the
    // group can still be restored and must get its children back.
    for (QGraphicsItem *parent = item->parentItem(); parent;
         parent = parent->parentItem()) {
      for (const auto &pair : snapshotItems_) {
        if (pair.second == parent)
          return;
      }
    }
  }
  snapshotItems_.erase(it);
  if (!item) {
    return;
  }

  // Descendants die with the parent; purge their snapshot entries too so no
  // dangling pointers remain in the map.
  QList<QGraphicsItem *> descendants;
  collectDescendants(item, descendants);
  for (QGraphicsItem *child : descendants) {
    for (auto snapIt = snapshotItems_.begin(); snapIt != snapshotItems_.end();
         ++snapIt) {
      if (snapIt->second == child) {
        snapshotItems_.erase(snapIt);
        break;
      }
    }
  }

  // Parked snapshots are normally detached already; never delete an item
  // that a scene still owns a pointer to.
  if (item->scene()) {
    item->scene()->removeItem(item);
  }
  delete item;
}

bool ItemStore::isPendingDeletion(const ItemId &id) const {
  for (const auto &pair : deletionQueue_) {
    if (pair.first == id) {
      return true;
    }
  }
  return false;
}

int ItemStore::itemCount() const { return static_cast<int>(items_.size()); }

std::vector<ItemId> ItemStore::allItemIds() const {
  std::vector<ItemId> result;
  result.reserve(items_.size());
  for (const auto &pair : items_) {
    result.push_back(pair.first);
  }
  return result;
}

void ItemStore::clear() {
  // Schedule all items for deletion
  std::vector<ItemId> ids;
  ids.reserve(items_.size());
  for (const auto &pair : items_) {
    ids.push_back(pair.first);
  }

  for (const auto &id : ids) {
    scheduleDelete(id);
  }

  // Also clear snapshot items
  for (auto &pair : snapshotItems_) {
    deletionQueue_.emplace_back(pair.first, pair.second);
  }
  snapshotItems_.clear();
}
