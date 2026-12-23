/**
 * @file canvas_diagram.cpp
 * @brief Canvas: what makes boxes and arrows behave like a diagram.
 */
#include "../core/diagram_layout.h"
#include "../core/item_store.h"
#include "../core/transform_action.h"
#include "architecture_elements.h"
#include "attachments.h"
#include "canvas.h"
#include "electronics_elements.h"
#include "latex_text_item.h"
#include <QInputDialog>
#include <QPointer>

void Canvas::beginAttachments(const QList<QGraphicsItem *> &moving) {
  attach_.reset();
  if (moving.isEmpty() || !itemStore())
    return;
  auto session = std::make_shared<Attachments::Session>(
      moving, documentItems(), itemStore(), lockCheck());
  if (!session->isEmpty())
    attach_ = std::move(session);
}

void Canvas::updateAttachments() {
  if (attach_)
    attach_->update();
}

void Canvas::finishAttachments(CompositeAction &undo) {
  if (!attach_)
    return;
  attach_->update();
  if (std::unique_ptr<Action> action = attach_->takeAction())
    undo.addAction(std::move(action));
  attach_.reset();
}

void Canvas::cancelAttachments() {
  if (attach_)
    attach_->restore();
  attach_.reset();
}

QList<QGraphicsItem *>
Canvas::withLabels(const QList<QGraphicsItem *> &items) const {
  QList<QGraphicsItem *> result = items;
  const QList<QGraphicsItem *> all = documentItems();
  QSet<QGraphicsItem *> have(items.cbegin(), items.cend());
  for (QGraphicsItem *item : items) {
    QGraphicsItem *label = item ? Attachments::labelFor(item, all) : nullptr;
    if (label && !have.contains(label) && !isItemLocked(label)) {
      have.insert(label);
      result.append(label);
    }
  }
  return result;
}

QGraphicsItem *Canvas::shapeLabelledBy(const QGraphicsItem *text) const {
  if (!text || !Attachments::isLabel(text))
    return nullptr;
  const QList<QGraphicsItem *> all = documentItems();
  for (QGraphicsItem *shape : all)
    if (Attachments::isShape(shape) && Attachments::labelOf(shape, all) == text)
      return shape;
  return nullptr;
}

bool Canvas::editGroupedText(const QPoint &viewportPos) {
  ItemStore *store = itemStore();
  LatexTextItem *text = nullptr;
  const QList<QGraphicsItem *> under = items(viewportPos);
  for (QGraphicsItem *item : under) {
    auto *candidate = dynamic_cast<LatexTextItem *>(item);
    if (candidate && candidate->parentItem() &&
        !isItemLocked(candidate->topLevelItem())) {
      text = candidate;
      break;
    }
  }
  if (!store || !text)
    return false;
  const Attachments::ItemRef ref = Attachments::refTo(text, *store);
  if (!ref.isValid())
    return false;
  const QString before = text->text();
  const QPointF centre = text->mapToScene(text->visibleCentre());
  const QPointer<ItemStore> guard = store;
  auto connection = std::make_shared<QMetaObject::Connection>();
  *connection =
      connect(text, &LatexTextItem::editingFinished, this,
              [this, guard, ref, before, centre, connection]() {
                disconnect(*connection);
                auto *target = dynamic_cast<LatexTextItem *>(
                    guard ? Attachments::resolve(ref, *guard) : nullptr);
                if (!target || target->text() == before)
                  return;
                if (target->text().trimmed().isEmpty()) {
                  target->setText(before); // ungroup first to delete it
                  return;
                }
                // It grows about its middle.
                const QGraphicsItem *parent = target->parentItem();
                const QPointF now = target->mapToScene(target->visibleCentre());
                if (parent)
                  target->setPos(target->pos() + parent->mapFromScene(centre) -
                                 parent->mapFromScene(now));
                // Text grouped in this session records its own edits.
                if (guard->idForItem(target).isValid())
                  return;
                const QString after = target->text();
                auto apply = [guard, ref](const QString &words) {
                  if (auto *item = dynamic_cast<LatexTextItem *>(
                          guard ? Attachments::resolve(ref, *guard) : nullptr))
                    item->setText(words);
                };
                addAction(std::make_unique<CallbackAction>(
                    tr("Edit Text"), [apply, before]() { apply(before); },
                    [apply, after]() { apply(after); }));
                emit canvasModified();
              });
  text->startEditing();
  return true;
}

void Canvas::rememberLabel(QGraphicsItem *text) {
  ItemStore *store = itemStore();
  const ItemId id = store ? store->idForItem(text) : ItemId();
  if (!id.isValid())
    return;
  labelShapes_.remove(id);
  const QList<QGraphicsItem *> all = documentItems();
  for (QGraphicsItem *shape : all) {
    const Attachments::Connector line = Attachments::asConnector(shape);
    if (line ? Attachments::lineLabel(line, all) != text
             : !Attachments::isShape(shape) ||
                   Attachments::labelOf(shape, all) != text)
      continue;
    const ItemId shapeId = store->idForItem(shape);
    if (shapeId.isValid())
      labelShapes_.insert(id, {shapeId, Attachments::offsetFrom(text, shape)});
    return;
  }
}

void Canvas::recentreLabel(const ItemId &text) {
  ItemStore *store = itemStore();
  const auto anchor = labelShapes_.constFind(text);
  if (!store || anchor == labelShapes_.constEnd())
    return;
  QGraphicsItem *shape = store->item(anchor->shape);
  if (const Attachments::Connector line = Attachments::asConnector(shape))
    Attachments::placeLineLabel(store->item(text), line);
  else if (shape) {
    if (auto *latex = dynamic_cast<LatexTextItem *>(store->item(text)))
      latex->setWrapWidth(Attachments::labelRoom(shape));
    Attachments::centreOn(store->item(text), shape, anchor->offset);
  }
}

void Canvas::editLineLabel(QGraphicsItem *line) {
  finishInlineEditing();
  scene_->clearSelection();
  const Attachments::Connector connector = Attachments::asConnector(line);
  auto *label = dynamic_cast<LatexTextItem *>(
      Attachments::lineLabel(connector, documentItems()));
  if (label && !isItemLocked(label)) {
    rememberLabel(label);
    label->startEditing();
    return;
  }
  if (activeLayerAcceptsNewItems())
    createTextItem(Attachments::sceneLine(connector).pointAt(0.5), line);
}

namespace {
/// A library symbol's name; null for any other item.
QString symbolName(const QGraphicsItem *item) {
  if (const auto *arch = dynamic_cast<const ArchitectureElementItem *>(item))
    return arch->label();
  if (const auto *part = dynamic_cast<const ElectronicsElementItem *>(item))
    return part->label();
  return {};
}

void setSymbolName(QGraphicsItem *item, const QString &name) {
  if (auto *arch = dynamic_cast<ArchitectureElementItem *>(item))
    arch->setLabel(name);
  else if (auto *part = dynamic_cast<ElectronicsElementItem *>(item))
    part->setLabel(name);
}
} // namespace

bool Canvas::editElementName(QGraphicsItem *item) {
  const QString current = symbolName(item);
  if (current.isNull())
    return false;
  finishInlineEditing();
  ItemStore *store = itemStore();
  const ItemId id = store ? store->idForItem(item) : ItemId();
  bool accepted = false;
  const QString name = QInputDialog::getText(
      this, tr("Rename"), tr("Name:"), QLineEdit::Normal, current, &accepted);
  // The item may have gone while the dialog was open.
  if (accepted && store && store->item(id))
    renameElement(store->item(id), name);
  return true;
}

void Canvas::renameElement(QGraphicsItem *element, const QString &name) {
  ItemStore *store = itemStore();
  const ItemId id = store ? store->idForItem(element) : ItemId();
  const QString before = symbolName(element);
  const QString after = name.trimmed();
  if (!id.isValid() || before.isNull() || after.isEmpty() || after == before)
    return;
  const auto apply = [self = QPointer<Canvas>(this), id](const QString &text) {
    if (!self || !self->itemStore())
      return;
    setSymbolName(self->itemStore()->item(id), text);
    emit self->canvasModified();
  };
  apply(after);
  addAction(std::make_unique<CallbackAction>(
      tr("Rename"), [apply, before]() { apply(before); },
      [apply, after]() { apply(after); }));
}

void Canvas::editShapeLabel(QGraphicsItem *shape) {
  finishInlineEditing();
  scene_->clearSelection();
  auto *label = dynamic_cast<LatexTextItem *>(
      Attachments::labelOf(shape, documentItems()));
  if (label && !isItemLocked(label)) {
    rememberLabel(label);
    label->startEditing();
    return;
  }
  if (activeLayerAcceptsNewItems())
    createTextItem(Attachments::outline(shape).boundingRect().center(), shape);
}

// ---------------------------------------------------------------------------
// Tidy Diagram
// ---------------------------------------------------------------------------

bool Canvas::tidyDiagram(std::optional<DiagramLayout::Direction> direction) {
  ItemStore *store = itemStore();
  if (!scene_ || !store || hasDragInProgress())
    return false;
  finishInlineEditing();
  const QList<QGraphicsItem *> all = documentItems();

  // Two or more selected shapes, or else everything arrows lead to.
  QList<QGraphicsItem *> chosen;
  for (QGraphicsItem *item : scene_->selectedItems())
    if (Attachments::isShape(item) && !isItemLocked(item))
      chosen.append(item);
  const bool selectionOnly = chosen.size() > 1;

  struct Joined {
    QGraphicsItem *arrow, *from, *to;
    QSizeF label;
  };
  QList<Joined> joined;
  for (QGraphicsItem *item : all) {
    if (!item->isVisible())
      continue;
    const Attachments::Ends ends = Attachments::endsOf(item, all);
    // What is inside a group stays where the group puts it.
    if (!ends.from || !ends.to || ends.from->parentItem() ||
        ends.to->parentItem() || isItemLocked(ends.from) ||
        isItemLocked(ends.to))
      continue;
    if (selectionOnly &&
        !(chosen.contains(ends.from) && chosen.contains(ends.to)))
      continue;
    const QGraphicsItem *label =
        Attachments::lineLabel(Attachments::asConnector(item), all);
    joined.append({item, ends.from, ends.to,
                   label ? Attachments::wordsRect(label).size() : QSizeF()});
  }
  if (joined.isEmpty()) {
    emit statusMessage(selectionOnly
                           ? tr("No arrows join the selected shapes")
                           : tr("Join shapes with arrows to tidy them up"));
    return false;
  }

  QList<QGraphicsItem *> shapes;
  for (const Joined &join : std::as_const(joined))
    for (QGraphicsItem *end : {join.from, join.to})
      if (!shapes.contains(end))
        shapes.append(end);

  // Keep the way most arrows already run.
  if (!direction) {
    qreal right = 0, down = 0;
    for (const Joined &join : std::as_const(joined)) {
      const QPointF by =
          Attachments::outline(join.to).boundingRect().center() -
          Attachments::outline(join.from).boundingRect().center();
      const qreal length = std::hypot(by.x(), by.y());
      if (length > 0) {
        right += by.x() * std::abs(by.x()) / (length * length);
        down += by.y() * std::abs(by.y()) / (length * length);
      }
    }
    using DiagramLayout::Direction;
    direction = std::abs(right) > std::abs(down)
                    ? (right > 0 ? Direction::Right : Direction::Left)
                    : (down >= 0 ? Direction::Down : Direction::Up);
  }

  QList<DiagramLayout::Node> nodes;
  QRectF before;
  for (QGraphicsItem *shape : std::as_const(shapes)) {
    const QRectF bounds = Attachments::outline(shape).boundingRect();
    nodes.append({bounds.size(), bounds.center()});
    before |= bounds;
  }
  QList<DiagramLayout::Edge> edges;
  for (const Joined &join : std::as_const(joined))
    edges.append({int(shapes.indexOf(join.from)), int(shapes.indexOf(join.to)),
                  join.label});
  DiagramLayout::Options options;
  options.direction = *direction;
  options.useHints = true;
  const QList<QPointF> centres = DiagramLayout::place(nodes, edges, options);

  // The tidied diagram takes the place of the untidy one.
  QRectF after;
  for (int i = 0; i < shapes.size(); ++i)
    after |= QRectF(
        centres[i] - QPointF(nodes[i].size.width(), nodes[i].size.height()) / 2,
        nodes[i].size);
  QPointF shift = before.center() - after.center();
  if (hasPage()) { // but does not leave the page if it fits
    const QRectF page = scene_->sceneRect();
    const QRectF there = after.translated(shift);
    if (there.width() <= page.width())
      shift.rx() += qMax(0.0, page.left() - there.left()) +
                    qMin(0.0, page.right() - there.right());
    if (there.height() <= page.height())
      shift.ry() += qMax(0.0, page.top() - there.top()) +
                    qMin(0.0, page.bottom() - there.bottom());
  }

  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(shapes, all, store, lockCheck());
  for (int i = 0; i < shapes.size(); ++i) {
    // Corners on whole pixels, where equal boxes in a row then line up.
    const QPointF half(nodes[i].size.width() / 2, nodes[i].size.height() / 2);
    const QPointF by =
        QPointF((centres[i] + shift - half).toPoint()) - (nodes[i].hint - half);
    if (by.isNull())
      continue;
    const QPointF from = shapes[i]->pos();
    shapes[i]->setPos(from + by);
    composite->addAction(std::make_unique<MoveAction>(
        store->idForItem(shapes[i]), store, from, shapes[i]->pos()));
  }
  follow.update();
  for (const Joined &join : std::as_const(joined)) {
    const Attachments::Connector line = Attachments::asConnector(join.arrow);
    QGraphicsItem *label = Attachments::lineLabel(line, all);
    if (label && !isItemLocked(label))
      Attachments::placeLineLabel(label, line, all);
  }
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));
  if (composite->isEmpty()) {
    emit statusMessage(tr("Already tidy"));
    return false;
  }
  addAction(std::move(composite));
  updateTransformHandles();
  emit canvasModified();
  revealRect(after.translated(shift));
  return true;
}
