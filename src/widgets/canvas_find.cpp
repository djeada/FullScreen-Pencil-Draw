/**
 * @file canvas_find.cpp
 * @brief Canvas: finding text in the drawing (Ctrl+F).
 */
#include "../core/item_store.h"
#include "architecture_elements.h"
#include "attachments.h"
#include "canvas.h"
#include "electronics_elements.h"
#include "latex_text_item.h"
#include "mermaid_text_item.h"
#include "search_bar.h"
#include "text_on_path_item.h"
#include <QPainter>

namespace {

/// The words an item shows, if any.
QString wordsOf(const QGraphicsItem *item) {
  if (const auto *text = dynamic_cast<const LatexTextItem *>(item))
    return text->text();
  if (const auto *path = dynamic_cast<const TextOnPathItem *>(item))
    return path->text();
  if (const auto *diagram = dynamic_cast<const MermaidTextItem *>(item))
    return diagram->mermaidCode();
  if (const auto *symbol = dynamic_cast<const ArchitectureElementItem *>(item))
    return symbol->label();
  if (const auto *part = dynamic_cast<const ElectronicsElementItem *>(item))
    return part->label();
  if (const auto *plain = dynamic_cast<const QGraphicsTextItem *>(item))
    return plain->toPlainText();
  return {};
}

} // namespace

void Canvas::openFind() {
  if (!findBar_) {
    findBar_ = new SearchBar(tr("Find in drawing…"), viewport());
    connect(findBar_, &SearchBar::searchTextChanged, this,
            [this]() { updateFind(true); });
    connect(findBar_, &SearchBar::findNext, this, [this]() { showFound(1); });
    connect(findBar_, &SearchBar::findPrevious, this,
            [this]() { showFound(-1); });
    connect(findBar_, &SearchBar::closed, this, [this]() {
      found_.clear();
      viewport()->update();
      setFocus();
    });
    // What was found may be moved, changed or deleted.
    connect(this, &Canvas::canvasModified, findBar_, [this]() {
      if (findBar_->isVisible())
        updateFind(false);
    });
  }
  finishInlineEditing();
  findBar_->activate();
  updateFind(true);
}

void Canvas::updateFind(bool show) {
  const Attachments::ItemRef current = found_.value(foundAt_);
  found_.clear();
  foundAt_ = 0;
  const QString wanted = findBar_->searchText().trimmed();
  ItemStore *store = itemStore();
  if (!wanted.isEmpty() && store) {
    QList<QPair<QPointF, Attachments::ItemRef>> places;
    const std::function<void(QGraphicsItem *)> look = [&](QGraphicsItem *item) {
      if (wordsOf(item).contains(wanted, Qt::CaseInsensitive))
        places.append({Attachments::wordsRect(item).center(),
                       Attachments::refTo(item, *store)});
      if (dynamic_cast<QGraphicsItemGroup *>(item))
        for (QGraphicsItem *child : item->childItems())
          look(child);
    };
    for (QGraphicsItem *item : documentItems())
      look(item);
    // As one reads: line by line, from left to right
    std::stable_sort(
        places.begin(), places.end(), [](const auto &a, const auto &b) {
          return a.first.y() != b.first.y() ? a.first.y() < b.first.y()
                                            : a.first.x() < b.first.x();
        });
    for (const auto &place : std::as_const(places)) {
      if (place.second.id == current.id &&
          place.second.childPath == current.childPath)
        foundAt_ = int(found_.size());
      found_.append(place.second);
    }
  }
  if (show)
    showFound(0);
  else
    findBar_->setMatchInfo(found_.isEmpty() ? 0 : foundAt_ + 1,
                           int(found_.size()));
  viewport()->update();
}

void Canvas::showFound(int step) {
  const int count = int(found_.size());
  if (count > 0) {
    foundAt_ = (foundAt_ + step + count) % count;
    if (QGraphicsItem *item =
            Attachments::resolve(found_.at(foundAt_), *itemStore()))
      revealRect(item->sceneBoundingRect());
  }
  findBar_->setMatchInfo(count ? foundAt_ + 1 : 0, count);
  viewport()->update();
}

void Canvas::drawFound(QPainter *painter) {
  if (found_.isEmpty() || !itemStore())
    return;
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  const qreal pixel = 1 / currentZoom_;
  for (int i = 0; i < found_.size(); ++i) {
    const QGraphicsItem *item =
        Attachments::resolve(found_.at(i), *itemStore());
    if (!item || !item->isVisible())
      continue;
    const bool current = i == foundAt_;
    painter->setPen(current ? QPen(QColor("#f97316"), 2.5 * pixel)
                            : QPen(Qt::NoPen));
    painter->setBrush(QColor(250, 204, 21, current ? 110 : 70));
    painter->drawRoundedRect(Attachments::wordsRect(item).adjusted(
                                 -3 * pixel, -3 * pixel, 3 * pixel, 3 * pixel),
                             4 * pixel, 4 * pixel);
  }
  painter->restore();
}
