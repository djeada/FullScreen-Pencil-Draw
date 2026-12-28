/**
 * @file canvas.cpp
 * @brief Implementation of the main drawing canvas widget.
 */
#include "canvas.h"
#include "../core/app_constants.h"
#include "../core/box_item.h"
#include "../core/document_exporter.h"
#include "../core/file_dialogs.h"
#include "../core/fill_utils.h"
#include "../core/image_filters.h"
#include "../core/item_store.h"
#include "../core/project_serializer.h"
#include "../core/recent_files_manager.h"
#include "../core/scene_controller.h"
#include "../core/transform_action.h"
#include "../core/undo_redo_manager.h"
#include "../tools/bezier_tool.h"
#include "../tools/lasso_selection_tool.h"
#include "../tools/text_on_path_tool.h"
#include "alignment_dialog.h"
#include "architecture_elements.h"
#include "attachments.h"
#include "brush_stroke_item.h"
#include "busy_spinner_overlay.h"
#include "color_curves_dialog.h"
#include "electronics_elements.h"
#include "element_factory.h"
#include "item_painting.h"
#include "latex_text_item.h"
#include "mermaid_text_item.h"
#include "perspective_transform_dialog.h"
#include "raster_layer_item.h"
#include "resize_canvas_dialog.h"
#include "rotation_dialog.h"
#include "scale_dialog.h"
#include "scan_document_dialog.h"
#include "text_on_path_item.h"
#include "transform_handle_item.h"
#include "wire_item.h"
#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QDebug>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsEllipseItem>
#include <QGraphicsItem>
#include <QGraphicsLineItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsRectItem>
#include <QGraphicsTextItem>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageSize>
#include <QPaintEvent>
#include <QPainterPathStroker>
#include <QPdfWriter>
#include <QPointer>
#include <QPushButton>
#include <QQueue>
#include <QRubberBand>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSet>
#include <QStyleOptionGraphicsItem>
#include <QStyleOptionRubberBand>
#include <QTabletEvent>
#include <QTimer>
#include <algorithm>
#ifdef HAVE_QT_SVG
#include <QSvgGenerator>
#include <QSvgRenderer>
#endif
#include <QUrl>
#include <QWheelEvent>
#include <cmath>
#include <memory>

// Pressure sensitivity constants
static constexpr qreal MIN_PRESSURE_THRESHOLD = 0.1;
static constexpr qreal MIN_POINT_DISTANCE = 1.0;
static constexpr qreal LENGTH_EPSILON = 0.001;
static constexpr int MAX_PRESSURE_BUFFER_SIZE = 200;
static constexpr int PRESSURE_BUFFER_TRIM_SIZE = 100;

// Clicks shorter than this (scene units) discard click-drag shape previews.
static constexpr qreal kDegenerateShapeEpsilon = 0.75;

// Supported image file extensions for drag-and-drop
static const QSet<QString> SUPPORTED_IMAGE_EXTENSIONS = {
    "png", "jpg", "jpeg", "bmp", "gif", "webp", "tiff", "tif"};

// Image MIME types for clipboard paste fallback
static const QStringList CLIPBOARD_IMAGE_MIME_TYPES = {
    "image/png", "image/jpeg", "image/bmp",
    "image/gif", "image/webp", "image/tiff"};

namespace {
constexpr qreal CURVED_ARROW_BASE_FACTOR = 0.28;
constexpr qreal CURVED_ARROW_MIN_OFFSET = 12.0;
constexpr qreal CURVED_ARROW_MAX_OFFSET = 240.0;
constexpr qreal CURVED_ARROW_MIN_LENGTH = 2.0;
constexpr int SELECTION_FALLBACK_RADIUS_PX = 10;

qreal curvedArrowMagnitudeForModifiers(Qt::KeyboardModifiers modifiers) {
  qreal factor = CURVED_ARROW_BASE_FACTOR;
  if (modifiers & Qt::AltModifier)
    factor = 0.45;
  if (modifiers & Qt::ControlModifier)
    factor = 0.16;
  return factor;
}

QPointF curvedArrowControlPoint(const QPointF &start, const QPointF &end,
                                Qt::KeyboardModifiers modifiers) {
  const QPointF diff = end - start;
  const qreal len = std::hypot(diff.x(), diff.y());
  const QPointF mid = (start + end) / 2.0;

  if (len < CURVED_ARROW_MIN_LENGTH)
    return mid;

  qreal offset = qBound(CURVED_ARROW_MIN_OFFSET,
                        len * curvedArrowMagnitudeForModifiers(modifiers),
                        CURVED_ARROW_MAX_OFFSET);
  QPointF normal(diff.y() / len, -diff.x() / len);
  if (modifiers & Qt::ShiftModifier) {
    normal = QPointF(-normal.x(), -normal.y());
  }

  return QPointF(mid.x() + normal.x() * offset, mid.y() + normal.y() * offset);
}

QPainterPath curvedArrowPath(const QPointF &start, const QPointF &end,
                             Qt::KeyboardModifiers modifiers, qreal arrowSize) {
  QPainterPath path;
  path.moveTo(start);

  QPointF ctrl = curvedArrowControlPoint(start, end, modifiers);
  path.quadTo(ctrl, end);

  QPointF tangent = end - ctrl;
  if (std::hypot(tangent.x(), tangent.y()) < CURVED_ARROW_MIN_LENGTH) {
    tangent = end - start;
  }

  const qreal angle = std::atan2(tangent.y(), tangent.x());
  const QPointF wingA = end - QPointF(std::cos(angle - M_PI / 6.0) * arrowSize,
                                      std::sin(angle - M_PI / 6.0) * arrowSize);
  const QPointF wingB = end - QPointF(std::cos(angle + M_PI / 6.0) * arrowSize,
                                      std::sin(angle + M_PI / 6.0) * arrowSize);
  path.moveTo(end);
  path.lineTo(wingA);
  path.moveTo(end);
  path.lineTo(wingB);

  return path;
}

Qt::KeyboardModifiers
effectiveCurvedArrowModifiers(Qt::KeyboardModifiers rawModifiers,
                              bool autoBendEnabled, bool manualFlip) {
  Qt::KeyboardModifiers modifiers = rawModifiers;
  if (!autoBendEnabled) {
    modifiers &= ~Qt::ShiftModifier;
    if (manualFlip) {
      modifiers |= Qt::ShiftModifier;
    }
  }
  return modifiers;
}

// Recolouring keeps an item's translucency (e.g. highlighter strokes) unless
// the user explicitly picked a translucent colour.
QColor keepAlpha(QColor picked, const QColor &previous) {
  if (picked.alpha() == 255)
    picked.setAlpha(previous.alpha());
  return picked;
}

QPen makeHighlighterPen(const QPen &basePen) {
  constexpr int kHighlighterAlpha = 96;
  constexpr qreal kMinimumHighlighterWidth = 12.0;
  constexpr qreal kHighlighterWidthScale = 3.0;

  QPen pen = basePen;
  QColor color = pen.color();
  color.setAlpha(qMin(color.alpha(), kHighlighterAlpha));
  pen.setColor(color);
  pen.setWidthF(
      qMax(kMinimumHighlighterWidth, pen.widthF() * kHighlighterWidthScale));
  pen.setCapStyle(Qt::RoundCap);
  pen.setJoinStyle(Qt::RoundJoin);
  return pen;
}

constexpr int COLOR_SELECTION_MARK = 255;

inline int colorDistanceSquared(QRgb a, QRgb b) {
  const int dr = qRed(a) - qRed(b);
  const int dg = qGreen(a) - qGreen(b);
  const int db = qBlue(a) - qBlue(b);
  const int da = qAlpha(a) - qAlpha(b);
  return dr * dr + dg * dg + db * db + da * da;
}
// The part of an object that is actually drawn: an unfilled shape is only its
// outline, although shape() includes the inside.
bool isUnfilledShape(const QGraphicsItem *item) {
  const int type = item->type();
  if (type != QGraphicsRectItem::Type && type != QGraphicsEllipseItem::Type &&
      type != QGraphicsPolygonItem::Type && type != QGraphicsPathItem::Type)
    return false;
  const QBrush brush =
      static_cast<const QAbstractGraphicsShapeItem *>(item)->brush();
  return brush.style() == Qt::NoBrush ||
         (brush.style() == Qt::SolidPattern && brush.color().alpha() == 0);
}

// An arrow is a line and a head, grouped; as a group its shape() is its whole
// bounding box.
bool isArrow(const QGraphicsItem *item) {
  if (item->type() != QGraphicsItemGroup::Type)
    return false;
  const QList<QGraphicsItem *> parts = item->childItems();
  if (parts.size() != 2)
    return false;
  const int first = parts[0]->type(), second = parts[1]->type();
  return (first == QGraphicsLineItem::Type &&
          second == QGraphicsPolygonItem::Type) ||
         (first == QGraphicsPolygonItem::Type &&
          second == QGraphicsLineItem::Type);
}

bool touchesParts(const QGraphicsItem *group, const QPainterPath &sceneArea) {
  const QList<QGraphicsItem *> parts = group->childItems();
  return std::any_of(parts.cbegin(), parts.cend(), [&](QGraphicsItem *part) {
    return sceneArea.intersects(part->sceneTransform().map(part->shape()));
  });
}

QPainterPath drawnShape(const QGraphicsItem *item, qreal slack = 0.0) {
  if (!isUnfilledShape(item))
    return item->shape();
  QPainterPath geometry;
  if (auto *rect = dynamic_cast<const QGraphicsRectItem *>(item)) {
    geometry = BoxItem::outlineOf(rect);
  } else if (auto *ellipse = dynamic_cast<const QGraphicsEllipseItem *>(item)) {
    geometry.addEllipse(ellipse->rect());
  } else if (auto *polygon = dynamic_cast<const QGraphicsPolygonItem *>(item)) {
    geometry.addPolygon(polygon->polygon());
    geometry.closeSubpath();
  } else if (auto *path = dynamic_cast<const QGraphicsPathItem *>(item)) {
    geometry = path->path();
  }
  const QPen pen = static_cast<const QAbstractGraphicsShapeItem *>(item)->pen();
  QPainterPathStroker stroker;
  stroker.setWidth(qMax<qreal>(1.0, pen.widthF()) + 2 * slack);
  return stroker.createStroke(geometry);
}
} // namespace

// Selected objects as project-format JSON, bottom of the stack first, with
// the wires that run between circuit elements among them: copying a circuit
// without its connections is never wanted.
static QJsonArray serializeForCopy(QList<QGraphicsItem *> items) {
  std::stable_sort(items.begin(), items.end(),
                   [](const QGraphicsItem *a, const QGraphicsItem *b) {
                     return a->zValue() < b->zValue();
                   });
  QSet<ElectronicsElementItem *> elements;
  QList<QGraphicsItem *> pending = items;
  while (!pending.isEmpty()) {
    QGraphicsItem *item = pending.takeLast();
    if (auto *element = dynamic_cast<ElectronicsElementItem *>(item))
      elements.insert(element);
    else
      pending.append(item->childItems());
  }
  for (ElectronicsElementItem *element : std::as_const(elements)) {
    for (WireItem *wire : element->connectedWires()) {
      if (wire && wire->scene() && !items.contains(wire) &&
          elements.contains(wire->sourceElement()) &&
          elements.contains(wire->destElement()))
        items.append(wire);
    }
  }
  QJsonArray array;
  for (QGraphicsItem *item : std::as_const(items)) {
    const QJsonObject obj = ProjectSerializer::serializeItem(item);
    if (!obj.isEmpty())
      array.append(obj);
  }
  return array;
}

// The non-wire entries of @p array, recreated in order (not yet in a scene).
// Flags come from deserializeItem(): replacing them would drop e.g.
// ItemSendsGeometryChanges that circuit elements need for wires.
static QList<QGraphicsItem *> deserializeCopies(const QJsonArray &array) {
  QList<QGraphicsItem *> copies;
  for (const QJsonValue &value : array) {
    const QJsonObject obj = value.toObject();
    if (obj["type"].toString() == QLatin1String("wire"))
      continue;
    if (QGraphicsItem *copy = ProjectSerializer::deserializeItem(obj))
      copies.append(copy);
  }
  return copies;
}

// Match each saved element key with the element recreated from that entry.
static void mapElementKeys(const QJsonObject &obj, QGraphicsItem *item,
                           QHash<QString, ElectronicsElementItem *> &elements) {
  if (auto *element = dynamic_cast<ElectronicsElementItem *>(item)) {
    elements.insert(obj["key"].toString(), element);
    return;
  }
  const QList<QGraphicsItem *> children = item->childItems();
  int next = 0;
  for (const QJsonValue &value : obj["children"].toArray()) {
    const QJsonObject child = value.toObject();
    if (child["type"].toString() != QLatin1String("wire") &&
        next < children.size())
      mapElementKeys(child, children.at(next++), elements);
  }
}

Canvas::Canvas(QWidget *parent)
    : QGraphicsView(parent), scene_(new QGraphicsScene(this)),
      sceneController_(nullptr), layerManager_(nullptr),
      tempShapeItem_(nullptr), currentShape_(Pen), currentPen_(Qt::white, 3),
      eraserPen_(Qt::black, 10), fillBrush_(Qt::white), currentPath_(nullptr),
      backgroundColor_(Qt::black), eraserPreview_(nullptr),
      backgroundImage_(nullptr), isPanning_(false),
      snapEngine_(GRID_SIZE, 10.0) {

  this->setScene(scene_);
  this->setRenderHint(QPainter::Antialiasing);
  this->setRenderHint(QPainter::SmoothPixmapTransform);
  this->setRenderHint(QPainter::TextAntialiasing);
  this->setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
  this->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
  this->setResizeAnchor(QGraphicsView::AnchorUnderMouse);
  this->setCacheMode(QGraphicsView::CacheBackground);
  scene_->setSceneRect(0, 0, 3000, 2000);

  scene_->setBackgroundBrush(backgroundColor_);

  scene_->setProperty("documentBackground", backgroundColor_);
  eraserPen_.setColor(backgroundColor_);

  // Initialize scene controller (single source of truth)
  sceneController_ = new SceneController(scene_, this);

  // Initialize layer manager
  layerManager_ = new LayerManager(scene_, this);
  layerManager_->setSceneController(sceneController_);
  layerManager_->setItemStore(sceneController_->itemStore());
  sceneController_->setLayerManager(layerManager_);
  connect(layerManager_, &LayerManager::layerRemoved, this,
          [this](Layer * /*layer*/) {
            // An in-progress Bezier path already lives on its layer; it is
            // about to be deleted, so the gesture must not touch it again.
            cancelActiveGesture();
            clearTransformHandles();
          });
  // Layer structure and properties are part of the saved document, but
  // most layer-panel operations are not recorded in the undo history.
  for (auto signal : {&LayerManager::layerAdded, &LayerManager::layerRemoved,
                      &LayerManager::layerChanged}) {
    connect(layerManager_, signal, this, [this]() { emit canvasModified(); });
  }
  connect(layerManager_, &LayerManager::layerOrderChanged, this,
          &Canvas::canvasModified);
  connect(layerManager_, &LayerManager::itemOrderChanged, this,
          &Canvas::canvasModified);
  const auto drawingChanged = [this]() {
    roomStale_ = true;
    scheduleRoomUpdate();
  };
  connect(this, &Canvas::canvasModified, this, drawingChanged);
  // Changing the page, and every scene change that is not a recorded edit.
  connect(scene_, &QGraphicsScene::sceneRectChanged, this, drawingChanged);

  if (sceneController_ && sceneController_->itemStore()) {
    // Re-editing existing text or diagram code changes the document too.
    connect(
        sceneController_->itemStore(), &ItemStore::itemRegistered, this,
        [this](const ItemId &id) {
          QGraphicsItem *item = itemStore()->item(id);
          if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
            connect(text, &LatexTextItem::textChanged, this,
                    &Canvas::canvasModified, Qt::UniqueConnection);
            connect(text, &LatexTextItem::editingFinished, this,
                    &Canvas::updateTransformHandles, Qt::UniqueConnection);
            connect(text, &LatexTextItem::editingCancelled, this,
                    &Canvas::updateTransformHandles, Qt::UniqueConnection);
            if (!text->property("editUndoText").isValid()) {
              // Re-edits of an existing label are undoable. Items created
              // by the text tool start untracked (their first edit is the
              // draw action) until that session ends.
              text->setProperty("editUndoText", text->text());
              connect(text, &LatexTextItem::textChanged, this, [this, id]() {
                auto *target =
                    dynamic_cast<LatexTextItem *>(itemStore()->item(id));
                if (!target || !target->property("editUndoText").isValid())
                  return;
                const QString oldText =
                    target->property("editUndoText").toString();
                const QString newText = target->text();
                if (target->property("editUndoPaused").toBool() ||
                    oldText == newText)
                  return;
                target->setProperty("editUndoText", newText);
                recentreLabel(id);
                QPointer<ItemStore> store = itemStore();
                auto apply = [this, store, id](const QString &value) {
                  if (auto *t = dynamic_cast<LatexTextItem *>(
                          store ? store->item(id) : nullptr)) {
                    t->setProperty("editUndoText", value);
                    t->setText(value);
                    recentreLabel(id);
                  }
                };
                recordTextEdit(id, "Edit Text", oldText, newText, apply);
              });
            }
          } else if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item)) {
            connect(mermaid, &MermaidTextItem::codeChanged, this,
                    &Canvas::canvasModified, Qt::UniqueConnection);
            if (!mermaid->property("editUndoText").isValid()) {
              mermaid->setProperty("editUndoText", mermaid->mermaidCode());
              connect(
                  mermaid, &MermaidTextItem::codeChanged, this, [this, id]() {
                    auto *target =
                        dynamic_cast<MermaidTextItem *>(itemStore()->item(id));
                    if (!target || !target->property("editUndoText").isValid())
                      return;
                    const QString oldCode =
                        target->property("editUndoText").toString();
                    const QString newCode = target->mermaidCode();
                    if (target->property("editUndoPaused").toBool() ||
                        oldCode == newCode)
                      return;
                    target->setProperty("editUndoText", newCode);
                    QPointer<ItemStore> store = itemStore();
                    auto apply = [store, id](const QString &value) {
                      if (auto *t = dynamic_cast<MermaidTextItem *>(
                              store ? store->item(id) : nullptr)) {
                        t->setProperty("editUndoText", value);
                        t->setMermaidCode(value);
                      }
                    };
                    recordTextEdit(id, "Edit Diagram", oldCode, newCode, apply);
                  });
            }
          } else if (auto *pathText = dynamic_cast<TextOnPathItem *>(item);
                     pathText &&
                     !pathText->property("editUndoHooked").toBool()) {
            // Double-click edits happen inside the item: record them.
            pathText->setProperty("editUndoHooked", true);
            connect(pathText, &TextOnPathItem::textEdited, this,
                    [this, id](const QString &oldText, const QString &newText) {
                      QPointer<ItemStore> store = itemStore();
                      auto apply = [store, id](const QString &text) {
                        if (auto *target = dynamic_cast<TextOnPathItem *>(
                                store ? store->item(id) : nullptr))
                          target->setText(text);
                      };
                      recordTextEdit(id, "Edit Text on Path", oldText, newText,
                                     apply);
                      emit canvasModified();
                    });
          }
        });
    connect(sceneController_->itemStore(), &ItemStore::itemAboutToBeDeleted,
            this, [this](const ItemId &id) {
              QMutableListIterator<TransformHandleItem *> it(transformHandles_);
              while (it.hasNext()) {
                TransformHandleItem *handle = it.next();
                if (!handle) {
                  it.remove();
                  continue;
                }
                if (handle->targetItemId().isValid() &&
                    handle->targetItemId() == id) {
                  handle->clearTargetItem();
                  if (scene_)
                    scene_->removeItem(handle);
                  delete handle;
                  it.remove();
                }
              }
            });
  }

  eraserPreview_ =
      scene_->addEllipse(0, 0, eraserPen_.width(), eraserPen_.width(),
                         QPen(Qt::gray), QBrush(Qt::NoBrush));
  eraserPreview_->setZValue(1e9); // above all layer content
  eraserPreview_->hide();

  this->setMouseTracking(true);
  // NoIndex avoids BSP re-indexing overhead during item drags.
  scene_->setItemIndexMethod(QGraphicsScene::NoIndex);

  // Enable drag and drop
  this->setAcceptDrops(true);

  currentPen_.setCapStyle(Qt::RoundCap);
  currentPen_.setJoinStyle(Qt::RoundJoin);

  // Connect to scene selection changes for transform handles
  connect(scene_, &QGraphicsScene::selectionChanged, this,
          &Canvas::updateTransformHandles);

  // Busy spinner overlay for long-running operations
  busySpinner_ = new BusySpinnerOverlay(this);
}

Canvas::~Canvas() {
  // Drop any in-progress path gesture (and its preview items) while the
  // scene is still alive; never commit one from a destructor.
  if (activePathTool_) {
    Tool *tool = activePathTool_;
    activePathTool_ = nullptr;
    tool->cancelGesture();
  }
  bezierTool_.reset();
  textOnPathTool_.reset();

  if (scene_) {
    disconnect(scene_, &QGraphicsScene::selectionChanged, this,
               &Canvas::updateTransformHandles);
  }
  resetColorSelection();
  clearTransformHandles();
  undoRedoManager_ = nullptr;
  undoStack_.clear();
  redoStack_.clear();
}

int Canvas::getCurrentBrushSize() const { return currentPen_.width(); }
QColor Canvas::getCurrentColor() const { return currentPen_.color(); }
double Canvas::getCurrentZoom() const { return currentZoom_ * 100.0; }
int Canvas::getCurrentOpacity() const { return currentOpacity_; }
bool Canvas::isGridVisible() const { return showGrid_; }
bool Canvas::isFilledShapes() const { return fillShapes_; }
bool Canvas::isSnapToGridEnabled() const { return snapToGrid_; }
bool Canvas::isSnapToObjectEnabled() const { return snapToObject_; }
bool Canvas::isRulerVisible() const { return showRuler_; }
bool Canvas::isMeasurementToolEnabled() const {
  return measurementToolEnabled_;
}

bool Canvas::hasActiveColorSelection() const {
  return !colorSelectionMask_.isNull() && colorSelectionHasPixels_ &&
         colorSelectionSource() != nullptr;
}

QGraphicsPixmapItem *Canvas::colorSelectionSource() const {
  if (colorSelectionOnBase_)
    return backgroundImage_;
  ItemStore *store = itemStore();
  return store ? dynamic_cast<QGraphicsPixmapItem *>(
                     store->item(colorSelectionItemId_))
               : nullptr;
}

void Canvas::setUndoRedoManager(UndoRedoManager *manager) {
  undoRedoManager_ = manager;
  // When the manager discards actions (history cap, redo invalidation,
  // clear), release any undo snapshots this store still parks so they don't
  // leak for the remainder of the session.
  // Register once per manager (listeners cannot be removed), and look the
  // store up when it runs so a replaced store is still reclaimed.
  if (manager && manager != discardListenerManager_) {
    discardListenerManager_ = manager;
    QPointer<Canvas> self(this);
    manager->addDiscardListener([self](const ItemId &id) {
      ItemStore *store = self ? self->itemStore() : nullptr;
      if (store && !store->contains(id)) {
        store->discardSnapshot(id);
      }
    });
  }
}

ItemStore *Canvas::itemStore() const {
  return sceneController_ ? sceneController_->itemStore() : nullptr;
}

ItemId Canvas::registerItem(QGraphicsItem *item) {
  if (!sceneController_ || !item) {
    return ItemId();
  }
  return sceneController_->addItem(item);
}

// Action management methods
void Canvas::addDrawAction(QGraphicsItem *item) {
  auto action = prepareDrawAction(item);
  if (action) {
    addAction(std::move(action));
  }
  lastDrawn_ = itemStore() ? itemStore()->idForItem(item) : ItemId();
  emit canvasModified();
}

std::unique_ptr<DrawAction> Canvas::prepareDrawAction(QGraphicsItem *item) {
  ItemStore *store = itemStore();
  ItemId itemId;
  if (store && item) {
    itemId = store->idForItem(item);
    if (!itemId.isValid()) {
      itemId = registerItem(item);
    }
  }

  // An item already placed in a layer stays there: the active layer may have
  // changed while its editor or path gesture was open.
  QUuid layerId;
  Layer *owner = nullptr;
  if (layerManager_) {
    owner =
        itemId.isValid() ? layerManager_->findLayerForItem(itemId) : nullptr;
    if (Layer *layer = owner ? owner : layerManager_->activeLayer()) {
      layerId = layer->id();
    }
  }

  auto onAdd = [this, layerId](QGraphicsItem *added) {
    if (!layerManager_ || !added)
      return;
    if (!layerId.isNull()) {
      if (Layer *layer = layerManager_->layer(layerId)) {
        layer->addItem(added);
        return;
      }
    }
    layerManager_->addItemToActiveLayer(added);
  };

  auto onRemove = [this](QGraphicsItem *removed) { onItemRemoved(removed); };

  std::unique_ptr<DrawAction> action;
  if (store && itemId.isValid()) {
    action = std::make_unique<DrawAction>(itemId, store, onAdd, onRemove);
  } else {
    qWarning() << "Cannot create DrawAction without ItemStore";
  }
  // Add item to active layer only when properly tracked
  if (action && layerManager_ && !owner) {
    layerManager_->addItemToActiveLayer(item);
  }
  return action;
}

void Canvas::recordTextEdit(const ItemId &id, const QString &description,
                            const QString &oldText, const QString &newText,
                            const std::function<void(const QString &)> &apply) {
  auto edit = std::make_unique<CallbackAction>(
      description, [apply, oldText]() { apply(oldText); },
      [apply, newText]() { apply(newText); });
  QGraphicsItem *item = itemStore() ? itemStore()->item(id) : nullptr;
  if (!item || !newText.trimmed().isEmpty()) {
    addAction(std::move(edit));
    return;
  }
  // Emptied: one undo step brings back both the object and its text.
  auto composite = std::make_unique<CompositeAction>();
  composite->addAction(std::move(edit));
  if (auto remove = prepareDeleteAction(item))
    composite->addAction(std::move(remove));
  if (sceneController_)
    sceneController_->removeItem(item, true);
  addAction(std::move(composite));
  emit canvasModified();
}

void Canvas::addDeleteAction(QGraphicsItem *item) {
  auto action = prepareDeleteAction(item);
  if (action) {
    addAction(std::move(action));
  }
}

std::unique_ptr<DeleteAction> Canvas::prepareDeleteAction(QGraphicsItem *item) {
  ItemStore *store = itemStore();
  ItemId itemId;
  if (store && item) {
    itemId = store->idForItem(item);
    if (!itemId.isValid()) {
      itemId = registerItem(item);
    }
  }

  QUuid layerId;
  int layerIndex = -1;
  if (layerManager_) {
    if (Layer *layer = layerManager_->findLayerForItem(item)) {
      layerId = layer->id();
      layerIndex = layer->indexOfItem(itemId);
    }
  }

  auto onAdd = [this, layerId, layerIndex](QGraphicsItem *added) {
    if (!layerManager_ || !added)
      return;
    if (!layerId.isNull()) {
      if (Layer *layer = layerManager_->layer(layerId)) {
        layer->addItem(added);
        // Undo puts the object back where it was in its layer's stack,
        // not on top of it.
        const ItemId addedId =
            itemStore() ? itemStore()->idForItem(added) : ItemId();
        const int current = layer->indexOfItem(addedId);
        const int target = qBound(0, layerIndex, layer->itemCount() - 1);
        if (layerIndex >= 0 && current >= 0 && current != target) {
          layer->moveItem(current, target);
          // The list order alone does not change how it draws.
          layerManager_->updateLayerZOrder();
          emit layerManager_->itemOrderChanged();
        }
        return;
      }
    }
    layerManager_->addItemToActiveLayer(added);
  };

  auto onRemove = [this](QGraphicsItem *removed) { onItemRemoved(removed); };

  std::unique_ptr<DeleteAction> action;
  if (store && itemId.isValid()) {
    action = std::make_unique<DeleteAction>(itemId, store, onAdd, onRemove);
  } else {
    qWarning() << "Cannot create DeleteAction without ItemStore";
  }
  return action;
}

void Canvas::onItemRemoved(QGraphicsItem *item) {
  if (!item)
    return;
  ItemStore *store = itemStore();
  ItemId removedId;
  if (store) {
    removedId = store->idForItem(item);
  }
  if (item == colorSelectionOverlay_) {
    colorSelectionOverlay_ = nullptr;
  }
  if ((removedId.isValid() && removedId == colorSelectionItemId_) ||
      item == backgroundImage_) {
    resetColorSelection();
  }
  if (layerManager_) {
    if (Layer *layer = layerManager_->findLayerForItem(item)) {
      layer->removeItem(item);
    }
  }

  // Remove any transform handles that reference this item.
  QMutableListIterator<TransformHandleItem *> it(transformHandles_);
  while (it.hasNext()) {
    TransformHandleItem *handle = it.next();
    if (!handle) {
      it.remove();
      continue;
    }
    if (removedId.isValid()) {
      if (handle->targetItemId().isValid() &&
          handle->targetItemId() == removedId) {
        handle->clearTargetItem();
        if (scene_)
          scene_->removeItem(handle);
        delete handle;
        it.remove();
      }
    } else if (handle->targetItem() == item) {
      // Clear the target item reference before deleting to avoid dangling
      // pointer access
      handle->clearTargetItem();
      if (scene_)
        scene_->removeItem(handle);
      delete handle;
      it.remove();
    }
  }
}

void Canvas::addAction(std::unique_ptr<Action> action) {
  if (actionGroup_) {
    actionGroup_->addAction(std::move(action));
    return;
  }
  if (undoRedoManager_) {
    undoRedoManager_->push(std::move(action), this);
  } else {
    undoStack_.push_back(std::move(action));
    clearRedoStack();
  }
}

void Canvas::clearRedoStack() {
  if (!undoRedoManager_) {
    redoStack_.clear();
  }
}

bool Canvas::hasNonNormalBlendModes() const {
  if (!layerManager_) {
    return false;
  }
  for (int i = 0; i < layerManager_->layerCount(); ++i) {
    Layer *layer = layerManager_->layer(i);
    if (layer && layer->blendMode() != Layer::BlendMode::Normal) {
      return true;
    }
  }
  return false;
}

namespace {
// Layers are painted item by item (see item_painting.h) rather than with
// QGraphicsScene::render, so compositing never has to toggle item
// visibility: hiding an item deselects it, drops its mouse grab and
// schedules yet another repaint.
void paintItemsInStackOrder(QPainter *painter, QList<QGraphicsItem *> items,
                            const QTransform &viewTransform,
                            const QRectF &visibleSceneRect) {
  std::stable_sort(items.begin(), items.end(),
                   [](QGraphicsItem *a, QGraphicsItem *b) {
                     return a->zValue() < b->zValue();
                   });
  for (QGraphicsItem *item : items) {
    if (item && item->sceneBoundingRect().intersects(visibleSceneRect))
      paintItemTree(painter, item, viewTransform);
  }
}
} // namespace

void Canvas::paintEvent(QPaintEvent *event) {
  if (!hasNonNormalBlendModes()) {
    // The ruler is pinned to the viewport: scrolling must repaint it, not
    // shift its old pixels along with the scene.
    const auto mode = showRuler_ ? QGraphicsView::FullViewportUpdate
                                 : QGraphicsView::SmartViewportUpdate;
    if (viewportUpdateMode() != mode)
      setViewportUpdateMode(mode);
    // No blend modes active — use default rendering for best performance
    QGraphicsView::paintEvent(event);
    return;
  }

  // Compositing renders the whole viewport anyway; partial updates would
  // leave stale pixels (e.g. of removed selection handles) outside the
  // scene's dirty rects.
  if (viewportUpdateMode() != QGraphicsView::FullViewportUpdate) {
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    viewport()->update();
  }

  // Custom layer-by-layer rendering with blend mode compositing: paint the
  // background, then each layer into an offscreen image composited with the
  // layer's blend mode, then non-layer items (handles, previews) on top.
  const QSize vpSize = viewport()->size();
  if (vpSize.isEmpty() || !scene_) {
    QGraphicsView::paintEvent(event);
    return;
  }

  const QTransform viewTransform = viewportTransform();
  const QRectF visibleSceneRect = mapToScene(viewport()->rect()).boundingRect();

  QImage result(vpSize, QImage::Format_ARGB32_Premultiplied);
  result.fill(Qt::transparent);
  QPainter resultPainter(&result);
  resultPainter.setRenderHints(renderHints());
  resultPainter.setWorldTransform(viewTransform);
  drawBackground(&resultPainter, visibleSceneRect);
  resultPainter.resetTransform();
  // The opened base image sits outside every layer, underneath them all.
  if (backgroundImage_)
    paintItemTree(&resultPainter, backgroundImage_, viewTransform);

  QSet<QGraphicsItem *> layerItemSet;
  for (int i = 0; i < layerManager_->layerCount(); ++i) {
    Layer *layer = layerManager_->layer(i);
    if (!layer)
      continue;
    const QList<QGraphicsItem *> layerItems = layer->items();
    for (QGraphicsItem *item : layerItems)
      layerItemSet.insert(item);
    if (!layer->isVisible() || layerItems.isEmpty())
      continue;

    QImage layerImage(vpSize, QImage::Format_ARGB32_Premultiplied);
    layerImage.fill(Qt::transparent);
    {
      QPainter layerPainter(&layerImage);
      layerPainter.setRenderHints(renderHints());
      paintItemsInStackOrder(&layerPainter, layerItems, viewTransform,
                             visibleSceneRect);
    }
    resultPainter.setCompositionMode(
        Layer::toCompositionMode(layer->blendMode()));
    resultPainter.drawImage(0, 0, layerImage);
    resultPainter.setCompositionMode(QPainter::CompositionMode_SourceOver);
  }

  // Remaining items outside every layer (transform handles, tool previews)
  // go on top.
  QList<QGraphicsItem *> overlayItems;
  for (QGraphicsItem *item : scene_->items()) {
    if (item && !item->parentItem() && !layerItemSet.contains(item) &&
        item != backgroundImage_)
      overlayItems.append(item);
  }
  paintItemsInStackOrder(&resultPainter, overlayItems, viewTransform,
                         visibleSceneRect);
  resultPainter.end();

  QPainter viewportPainter(viewport());
  viewportPainter.drawImage(0, 0, result);

  viewportPainter.setRenderHints(renderHints());
  viewportPainter.setWorldTransform(viewTransform);
  drawForeground(&viewportPainter, visibleSceneRect); // snap guides, ruler
  viewportPainter.resetTransform();

  // QGraphicsView::paintEvent normally draws the rubber band itself.
  if (rubberBandRect().isValid()) {
    QStyleOptionRubberBand option;
    option.initFrom(viewport());
    option.rect = rubberBandRect();
    option.shape = QRubberBand::Rectangle;
    style()->drawControl(QStyle::CE_RubberBand, &option, &viewportPainter,
                         viewport());
  }
}

void Canvas::drawBackground(QPainter *painter, const QRectF &rect) {
  QGraphicsView::drawBackground(painter, rect);
  if (pageFixed_) {
    // The page lies on a grey desk: what is off the page is not exported.
    const QRectF page = scene_->sceneRect();
    painter->save();
    painter->fillRect(rect, QColor(72, 76, 84));
    if (backgroundColor_.alpha() < 255) {
      // The usual checker pattern shows through where nothing is painted.
      static const QPixmap checker = [] {
        QPixmap tile(16, 16);
        tile.fill(QColor(255, 255, 255));
        QPainter p(&tile);
        p.fillRect(0, 0, 8, 8, QColor(204, 204, 204));
        p.fillRect(8, 8, 8, 8, QColor(204, 204, 204));
        return tile;
      }();
      QBrush brush(checker);
      // Squares keep their size on screen whatever the zoom.
      brush.setTransform(
          QTransform::fromScale(1.0 / currentZoom_, 1.0 / currentZoom_));
      painter->fillRect(page & rect, brush);
    }
    painter->fillRect(page & rect, backgroundColor_);
    painter->restore();
  }
  if (showGrid_) {
    // Faint against the canvas, whatever its colour.
    const QColor ink =
        qGray(backgroundColor_.rgb()) > 127 ? Qt::black : Qt::white;
    painter->setPen(QPen(QColor(ink.red(), ink.green(), ink.blue(), 60), 0.5));
    qreal left = int(rect.left()) - (int(rect.left()) % GRID_SIZE);
    qreal top = int(rect.top()) - (int(rect.top()) % GRID_SIZE);
    QVector<QLineF> lines;
    for (qreal x = left; x < rect.right(); x += GRID_SIZE)
      lines.append(QLineF(x, rect.top(), x, rect.bottom()));
    for (qreal y = top; y < rect.bottom(); y += GRID_SIZE)
      lines.append(QLineF(rect.left(), y, rect.right(), y));
    painter->drawLines(lines);
  }
}

void Canvas::setShape(const QString &shapeType) {
  if (shapeType == "Line") {
    currentShape_ = Line;
    setCursor(Qt::CrossCursor);
  } else if (shapeType == "Rectangle") {
    currentShape_ = Rectangle;
    setCursor(Qt::CrossCursor);
  } else if (shapeType == "Diamond") {
    currentShape_ = Diamond;
    setCursor(Qt::CrossCursor);
  } else if (shapeType == "Circle") {
    currentShape_ = Circle;
    setCursor(Qt::CrossCursor);
  } else if (shapeType == "Selection") {
    currentShape_ = Selection;
    setCursor(Qt::ArrowCursor);
    this->setDragMode(QGraphicsView::RubberBandDrag);
  } else if (shapeType == "LassoSelection") {
    currentShape_ = LassoSelection;
    setCursor(Qt::CrossCursor);
    this->setDragMode(QGraphicsView::NoDrag);
  } else if (shapeType == "Area" || shapeType == "FreeArea") {
    currentShape_ = shapeType == "Area" ? Area : FreeArea;
    setCursor(Qt::CrossCursor);
    this->setDragMode(QGraphicsView::NoDrag);
  } else if (shapeType == "ColorSelect") {
    currentShape_ = ColorSelect;
    setCursor(Qt::PointingHandCursor);
  }
  if (!scene_)
    return;
  if (currentShape_ != Eraser && currentShape_ != PixelEraser) {
    hideEraserPreview();
    // Collected once: a per-item layer lookup would be quadratic.
    QSet<QGraphicsItem *> onLockedLayers;
    if (layerManager_) {
      for (int i = 0; i < layerManager_->layerCount(); ++i) {
        Layer *layer = layerManager_->layer(i);
        if (layer && layer->isLocked()) {
          const QList<QGraphicsItem *> layerItems = layer->items();
          for (QGraphicsItem *layerItem : layerItems)
            onLockedLayers.insert(layerItem);
        }
      }
    }
    for (auto item : scene_->items()) {
      // What is inside an object is not an object: a group's members must
      // not become separately selectable.
      if (!item || item->parentItem())
        continue;
      if (item != eraserPreview_ && item != backgroundImage_ &&
          item != colorSelectionOverlay_ &&
          item->type() != TransformHandleItem::Type &&
          item->type() != RasterLayerItem::Type) {
        // Keep locked items (and items on locked layers) pinned.
        QGraphicsItem *top = item->topLevelItem();
        const bool locked =
            item->data(0).toString() == QLatin1String("locked") ||
            top->data(0).toString() == QLatin1String("locked") ||
            onLockedLayers.contains(top);
        item->setFlag(QGraphicsItem::ItemIsSelectable, !locked);
        item->setFlag(QGraphicsItem::ItemIsMovable, !locked);
      }
    }
  }
  if (currentShape_ != Selection && currentShape_ != LassoSelection) {
    scene_->clearSelection();
    this->setDragMode(QGraphicsView::NoDrag);
    clearTransformHandles();
  }
  if (currentShape_ == ColorSelect) {
    if (colorSelectionOverlay_) {
      refreshColorSelectionOverlay(); // the image may have moved meanwhile
    }
  } else if (colorSelectionOverlay_) {
    colorSelectionOverlay_->hide();
  }
  isPanning_ = false;
  cleanupTransientToolState();
}

bool Canvas::createsItems(ShapeType shape) {
  switch (shape) {
  case Text:
  case Mermaid:
  case Fill:
  case Pen:
  case Highlighter:
  case Rectangle:
  case Diamond:
  case Circle:
  case Line:
  case Arrow:
  case CurvedArrow:
  case Wire:
  case Bezier:
  case TextOnPath:
    return true;
  default:
    return false;
  }
}

bool Canvas::activeLayerAcceptsNewItems() {
  Layer *layer = layerManager_ ? layerManager_->activeLayer() : nullptr;
  if (!layer)
    return true;
  if (!layer->isVisible() || layer->isLocked()) {
    // Adding to it would create an invisible or unselectable item.
    emit statusMessage(
        tr("The active layer \"%1\" is %2: unhide/unlock it or pick "
           "another layer to draw.")
            .arg(layer->name(),
                 !layer->isVisible() ? tr("hidden") : tr("locked")));
    return false;
  }
  return true;
}

void Canvas::abortInProgressDrawing() {
  // Multi-click path gestures own preview items of their own.
  cancelActiveGesture();
  // Wire preview / pin highlight, and any lingering path-tool state.
  cleanupTransientToolState();

  auto dropPreview = [this](QGraphicsItem *&item) {
    if (!item) {
      return;
    }
    if (item->scene()) {
      item->scene()->removeItem(item);
    }
    delete item;
    item = nullptr;
  };

  QGraphicsItem *path = currentPath_;
  dropPreview(path);
  currentPath_ = nullptr;
  dropPreview(tempShapeItem_);
  delete currentStroke_;
  currentStroke_ = nullptr;
  QGraphicsItem *lasso = lassoPathItem_;
  dropPreview(lasso);
  lassoPathItem_ = nullptr;

  lassoDrawing_ = false;
  lassoPoints_.clear();
  pointBuffer_.clear();
  pressureBuffer_.clear();
  pressureCommitted_ = QPainterPath();
  isPanning_ = false;

  // The tool itself stays selected – re-arm it so drawing works immediately
  // after the document is replaced.
  activePathTool_ = pathToolFor(currentShape_);
  if (activePathTool_) {
    activePathTool_->activate();
  }
}

// ---------------------------------------------------------------------------
// Transient tool state cleanup – called on every tool switch.
// ---------------------------------------------------------------------------

void Canvas::commitSelectionMove() {
  if (trackingSelectionMove_) {
    if (ItemStore *store = itemStore()) {
      auto moveAction = std::make_unique<CompositeAction>();
      for (auto it = selectionMoveStartPositions_.cbegin();
           it != selectionMoveStartPositions_.cend(); ++it) {
        const ItemId id = it.key();
        QGraphicsItem *item = store->item(id);
        if (!item)
          continue;
        const QPointF oldPos = it.value();
        const QPointF newPos = item->pos();
        if (QLineF(oldPos, newPos).length() > 0.01) {
          moveAction->addAction(
              std::make_unique<MoveAction>(id, store, oldPos, newPos));
        }
      }
      finishAttachments(*moveAction);
      if (!moveAction->isEmpty()) {
        addAction(std::move(moveAction));
        emit canvasModified();
      }
    }
  }
  trackingSelectionMove_ = false;
  selectionMoveStartPositions_.clear();
}

bool Canvas::duplicateDraggedItems() {
  ItemStore *store = itemStore();
  if (!trackingSelectionMove_ || !store)
    return false;
  QList<QPair<QGraphicsItem *, QPointF>> moved; // item, where it started
  for (auto it = selectionMoveStartPositions_.cbegin();
       it != selectionMoveStartPositions_.cend(); ++it) {
    QGraphicsItem *item = store->item(it.key());
    if (item && QLineF(it.value(), item->pos()).length() > 0.01)
      moved.append({item, it.value()});
  }
  if (moved.isEmpty() || !activeLayerAcceptsNewItems())
    return false;
  // Labels came along with their shapes; they are copied with them, and go
  // back with them.
  const int dragged = moved.size();
  const QList<QGraphicsItem *> all = documentItems();
  for (int i = 0; i < dragged; ++i) {
    QGraphicsItem *shape = moved.at(i).first;
    QGraphicsItem *label = Attachments::labelFor(shape, all);
    if (!label || isItemLocked(label) ||
        std::any_of(moved.cbegin(), moved.cend(),
                    [label](const auto &m) { return m.first == label; }))
      continue;
    moved.append({label, label->pos() - (shape->pos() - moved.at(i).second)});
  }
  std::sort(moved.begin(), moved.end(), [](const auto &a, const auto &b) {
    return a.first->zValue() < b.first->zValue();
  });
  // All or nothing: otherwise the drag is recorded as a plain move.
  QList<QGraphicsItem *> originals;
  for (const auto &entry : moved)
    originals.append(entry.first);
  const QJsonArray array = serializeForCopy(originals);
  QList<QGraphicsItem *> copies = deserializeCopies(array);
  if (copies.size() != originals.size()) {
    qDeleteAll(copies);
    return false;
  }
  trackingSelectionMove_ = false;
  selectionMoveStartPositions_.clear();
  cancelAttachments(); // the originals stay where they were
  auto composite = std::make_unique<CompositeAction>();
  for (int i = 0; i < copies.size(); ++i) {
    moved.at(i).first->setPos(moved.at(i).second);
    scene_->addItem(copies.at(i));
    if (auto action = prepareDrawAction(copies.at(i)))
      composite->addAction(std::move(action));
  }
  const QList<QGraphicsItem *> wires = addWireCopies(array, copies);
  for (QGraphicsItem *wire : wires) {
    if (auto action = prepareDrawAction(wire))
      composite->addAction(std::move(action));
  }
  copies.append(wires);
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
  scene_->clearSelection();
  for (QGraphicsItem *copy : copies)
    copy->setSelected(true);
  return true;
}

void Canvas::cleanupTransientToolState() {
  // A move or handle drag still in progress (e.g. a tool key pressed while
  // the button is held) must land in the history before its handles and
  // tracking state go away, or it could never be undone.
  if (drawingArea_ || lift_.pending || lift_.action)
    areaRelease(QPointF());
  // An area left behind would still take Delete, Copy and Enter.
  clearArea();
  commitSelectionMove();
  // (Recording it marks the document modified via the history.)
  createTransformUndoActions();
  // Pixel edits are applied live; switching tools mid-drag commits them as
  // one undo step rather than leaving them outside the history.
  endPixelErase();
  endRasterStroke();
  // An object-erase sweep cut short by a tool switch still has to be one
  // undo step; left pending it would attach to the next unrelated sweep.
  endEraseStroke();
  // End an in-progress Bezier / text-on-path gesture before switching away,
  // so no half-built preview items are left in the scene.
  if (activePathTool_) {
    Tool *tool = activePathTool_;
    activePathTool_ = nullptr;
    tool->deactivate();
  }

  if (wireTempPath_) {
    if (scene_)
      scene_->removeItem(wireTempPath_);
    delete wireTempPath_;
    wireTempPath_ = nullptr;
  }
  if (pinHighlight_) {
    if (scene_)
      scene_->removeItem(pinHighlight_);
    delete pinHighlight_;
    pinHighlight_ = nullptr;
  }
  wireSrcElem_ = nullptr;
  wireSrcPin_ = -1;

  // Abort any in-progress drawing gesture so switching tools mid-drag never
  // leaks uncommitted preview items into the scene.
  if (tempShapeItem_) {
    if (scene_)
      scene_->removeItem(tempShapeItem_);
    delete tempShapeItem_;
    tempShapeItem_ = nullptr;
  }
  if (currentPath_) {
    if (scene_)
      scene_->removeItem(currentPath_);
    delete currentPath_;
    currentPath_ = nullptr;
  }
  delete currentStroke_;
  currentStroke_ = nullptr;
  nearDrag_ = false;
  hasActiveSnap_ = false; // the guides belonged to the abandoned gesture
  viewport()->update();
  pointBuffer_.clear();
  pressureBuffer_.clear();
  pressureCommitted_ = QPainterPath();
  tabletActive_ = false;
  if (lassoPathItem_) {
    if (scene_)
      scene_->removeItem(lassoPathItem_);
    delete lassoPathItem_;
    lassoPathItem_ = nullptr;
  }
  lassoPoints_.clear();
  lassoDrawing_ = false;

  // Tool buttons don't take focus, so an open text/mermaid editor would never
  // see a focus-out and would stay open across the tool switch.
  finishInlineEditing();
}

bool Canvas::isLayerLocked(QGraphicsItem *item) const {
  Layer *layer = layerManager_ && item
                     ? layerManager_->findLayerForItem(item->topLevelItem())
                     : nullptr;
  return layer && layer->isLocked();
}

bool Canvas::isItemLocked(QGraphicsItem *item) const {
  if (!item)
    return false;
  QGraphicsItem *top = item->topLevelItem();
  if (item->data(0).toString() == QLatin1String("locked") ||
      top->data(0).toString() == QLatin1String("locked"))
    return true;
  if (!layerManager_)
    return false;
  // Cheap pre-check: the per-item layer lookup is linear, and this runs for
  // every scene item on each tool switch.
  bool anyLayerLocked = false;
  for (int i = 0; i < layerManager_->layerCount() && !anyLayerLocked; ++i) {
    Layer *layer = layerManager_->layer(i);
    anyLayerLocked = layer && layer->isLocked();
  }
  if (!anyLayerLocked)
    return false;
  Layer *layer = layerManager_->findLayerForItem(top);
  return layer && layer->isLocked();
}

void Canvas::finishInlineEditing(const QGraphicsItem *except) {
  if (!scene_)
    return;
  // Collect first: finishing a still-empty new item removes it from the scene.
  QList<QPointer<QGraphicsObject>> editing;
  for (QGraphicsItem *item : scene_->items()) {
    if (item == except)
      continue;
    if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
      if (text->isEditing())
        editing.append(text);
    } else if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item)) {
      if (mermaid->isEditing())
        editing.append(mermaid);
    }
  }
  for (const QPointer<QGraphicsObject> &obj : editing) {
    if (auto *text = qobject_cast<LatexTextItem *>(obj.data()))
      text->finishEditing();
    else if (auto *mermaid = qobject_cast<MermaidTextItem *>(obj.data()))
      mermaid->finishEditing();
  }
}

void Canvas::setPenTool() {
  cleanupTransientToolState();
  currentShape_ = Pen;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
}

void Canvas::setHighlighterTool() {
  cleanupTransientToolState();
  currentShape_ = Highlighter;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
}

void Canvas::setEraserTool() {
  cleanupTransientToolState();
  currentShape_ = Eraser;
  tempShapeItem_ = nullptr;
  eraserPen_.setColor(backgroundColor_);
  this->setDragMode(QGraphicsView::NoDrag);
  if (!scene_)
    return;
  scene_->clearSelection();
  for (auto item : scene_->items()) {
    if (!item)
      continue;
    if (item != eraserPreview_ && item != backgroundImage_ &&
        item != colorSelectionOverlay_) {
      item->setFlag(QGraphicsItem::ItemIsSelectable, false);
      item->setFlag(QGraphicsItem::ItemIsMovable, false);
    }
  }
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::BlankCursor);
  isPanning_ = false;
  // The system cursor is hidden: show the ring without waiting for a move.
  if (viewport()->underMouse())
    updateEraserPreview(mapToScene(viewport()->mapFromGlobal(QCursor::pos())));
}

void Canvas::setPixelEraserTool() {
  setEraserTool(); // same pointer handling and preview
  currentShape_ = PixelEraser;
  pixelEraseHinted_ = false;
}

void Canvas::setPixelEraserStrength(int percent) {
  pixelEraserStrength_ = qBound(1, percent, 100) / 100.0;
}

void Canvas::setPixelEraserHardness(int percent) {
  pixelEraserHardness_ = qBound(0, percent, 100) / 100.0;
}

void Canvas::setTextTool() {
  cleanupTransientToolState();
  currentShape_ = Text;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::IBeamCursor);
  isPanning_ = false;
}

void Canvas::setMermaidTool() {
  cleanupTransientToolState();
  currentShape_ = Mermaid;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
}

void Canvas::setFillTool() {
  cleanupTransientToolState();
  currentShape_ = Fill;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::PointingHandCursor);
  isPanning_ = false;
}

void Canvas::setColorSelectTool() {
  cleanupTransientToolState();
  currentShape_ = ColorSelect;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_) {
    refreshColorSelectionOverlay(); // the image may have moved meanwhile
  }
  setCursor(Qt::PointingHandCursor);
  isPanning_ = false;
}

void Canvas::setArrowTool() {
  cleanupTransientToolState();
  currentShape_ = Arrow;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
}

void Canvas::setWireTool() {
  cleanupTransientToolState();
  currentShape_ = Wire;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
}

void Canvas::setCurvedArrowTool() {
  cleanupTransientToolState();
  currentShape_ = CurvedArrow;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
}

bool Canvas::finishActiveGesture() {
  if (!activePathTool_ || !activePathTool_->hasActiveGesture()) {
    return false;
  }
  activePathTool_->finishGesture();
  return true;
}

static QPolygonF diamondIn(const QRectF &rect) {
  return QPolygonF({QPointF(rect.center().x(), rect.top()),
                    QPointF(rect.right(), rect.center().y()),
                    QPointF(rect.center().x(), rect.bottom()),
                    QPointF(rect.left(), rect.center().y())});
}

static void applyStrokeStyle(QPen &pen, Qt::PenStyle style) {
  // Qt's built-in patterns nearly close up under round caps (which add one
  // pen width to every dash), so use wider ones.
  if (style == Qt::DashLine)
    pen.setDashPattern({3.0, 3.0});
  else if (style == Qt::DotLine)
    pen.setDashPattern({0.1, 2.5});
  else
    pen.setStyle(Qt::SolidLine);
}

QPen Canvas::shapePen() const {
  QPen pen = currentPen_;
  applyStrokeStyle(pen, strokeStyle_);
  return pen;
}

void Canvas::setStrokeStyle(Qt::PenStyle style) {
  strokeStyle_ = style;
  if (scene_) // the Bezier tool reads it from here
    scene_->setProperty("strokeStyle", static_cast<int>(style));
  if (isSelectionTool())
    restyleSelection(QString(), [style](Style &s) {
      if (s.takesStrokeStyle)
        applyStrokeStyle(s.pen, style);
    });
}

// Shift snaps a line to 15 degree steps.
QPointF Canvas::constrainedLineEnd(const QPointF &start, const QPointF &end) {
  QLineF line(start, end);
  line.setAngle(qRound(line.angle() / 15.0) * 15.0);
  return line.p2();
}

QPointF Canvas::updateShapePreview(const QPointF &end,
                                   Qt::KeyboardModifiers modifiers) {
  const bool constrain = modifiers & Qt::ShiftModifier;
  if (currentShape_ == Line || currentShape_ == Arrow) {
    const QPointF tip = constrain ? constrainedLineEnd(startPoint_, end) : end;
    if (auto *line = dynamic_cast<QGraphicsLineItem *>(tempShapeItem_)) {
      QLineF shown(startPoint_, tip);
      QList<QPainterPath> holds;
      // Show where it will really run, and what it will hold on to.
      if (currentShape_ == Arrow && !(modifiers & Qt::ControlModifier))
        shown = Attachments::snapToShapes(shown, documentItems(),
                                          attachTolerance(), &holds);
      line->setLine(shown);
      setAttachHints(holds);
    }
    return tip;
  }
  QPointF delta = end - startPoint_;
  if (constrain) {
    const qreal side = qMax(qAbs(delta.x()), qAbs(delta.y()));
    delta =
        QPointF(std::copysign(side, delta.x()), std::copysign(side, delta.y()));
  }
  const QPointF corner = startPoint_ + delta;
  const QPointF anchor =
      (modifiers & Qt::AltModifier) ? startPoint_ - delta : startPoint_;
  const QRectF rect = QRectF(anchor, corner).normalized();
  if (auto *box = dynamic_cast<QGraphicsRectItem *>(tempShapeItem_))
    box->setRect(rect);
  else if (auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(tempShapeItem_))
    ellipse->setRect(rect);
  else if (auto *diamond = dynamic_cast<QGraphicsPolygonItem *>(tempShapeItem_))
    diamond->setPolygon(diamondIn(rect));
  return corner;
}

void Canvas::panBy(const QPoint &viewDelta) {
  horizontalScrollBar()->setValue(horizontalScrollBar()->value() -
                                  viewDelta.x());
  verticalScrollBar()->setValue(verticalScrollBar()->value() - viewDelta.y());
}

bool Canvas::isTyping() const {
  // A text item keeps scene focus after editing ends, so focus alone does
  // not mean the user is typing.
  for (QGraphicsItem *item = scene_ ? scene_->focusItem() : nullptr; item;
       item = item->parentItem()) {
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      return text->isEditing();
    if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item))
      return mermaid->isEditing();
    if (dynamic_cast<QGraphicsProxyWidget *>(item) && !item->parentItem())
      return true;
    if (auto *plain = dynamic_cast<QGraphicsTextItem *>(item))
      return plain->textInteractionFlags() & Qt::TextEditable;
  }
  return false;
}

bool Canvas::nudgeSelection(const QKeyEvent *event) {
  if ((currentShape_ != Selection && currentShape_ != LassoSelection) ||
      !scene_ || isTyping() || leftButtonDown_ ||
      (event->modifiers() &
       (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
    return false;
  const qreal step = (event->modifiers() & Qt::ShiftModifier) ? 5.0 : 1.0;
  QPointF delta;
  switch (event->key()) {
  case Qt::Key_Left:
    delta.rx() = -step;
    break;
  case Qt::Key_Right:
    delta.rx() = step;
    break;
  case Qt::Key_Up:
    delta.ry() = -step;
    break;
  case Qt::Key_Down:
    delta.ry() = step;
    break;
  default:
    return false;
  }
  ItemStore *store = itemStore();
  if (!store)
    return false;
  QList<QPair<ItemId, QGraphicsItem *>> targets;
  for (QGraphicsItem *item : scene_->selectedItems()) {
    if (!(item->flags() & QGraphicsItem::ItemIsMovable) || isItemLocked(item))
      continue;
    const ItemId id = store->idForItem(item);
    if (id.isValid())
      targets.append({id, item});
  }
  if (targets.isEmpty())
    return false;

  // Key repeat extends the previous step as long as nothing else (undo,
  // another selection) has touched the same objects.
  const bool extend =
      event->isAutoRepeat() && nudge_ &&
      nudge_->positions.size() == targets.size() &&
      std::all_of(targets.cbegin(), targets.cend(), [this](const auto &t) {
        return nudge_->positions.contains(t.first) &&
               nudge_->positions.value(t.first).second == t.second->pos();
      });
  if (!extend) {
    nudge_ = std::make_shared<Nudge>();
    for (const auto &t : targets)
      nudge_->positions.insert(t.first, {t.second->pos(), t.second->pos()});
    QList<QGraphicsItem *> moving;
    for (const auto &t : targets)
      moving.append(t.second);
    nudge_->attached = std::make_shared<Attachments::Session>(
        moving, documentItems(), store, lockCheck());
  }
  for (const auto &t : targets) {
    t.second->moveBy(delta.x(), delta.y());
    nudge_->positions[t.first].second = t.second->pos();
  }
  nudge_->attached->update();
  if (!extend) {
    QPointer<ItemStore> guard = store;
    const std::shared_ptr<Nudge> state = nudge_;
    auto apply = [guard, state](bool after) {
      for (auto it = state->positions.cbegin(); it != state->positions.cend();
           ++it)
        if (QGraphicsItem *item = guard ? guard->item(it.key()) : nullptr)
          item->setPos(after ? it.value().second : it.value().first);
      if (!guard)
        return;
      if (after)
        state->attached->update();
      else
        state->attached->restore();
    };
    addAction(std::make_unique<CallbackAction>(
        tr("Move"), [apply]() { apply(false); }, [apply]() { apply(true); }));
  }
  updateTransformHandles();
  emit canvasModified();
  return true;
}

void Canvas::keyReleaseEvent(QKeyEvent *event) {
  if (event && event->key() == Qt::Key_Space && !event->isAutoRepeat() &&
      spaceHeld_) {
    spaceHeld_ = false;
    if (viewPanButton_ == Qt::NoButton)
      viewport()->unsetCursor();
    event->accept();
    return;
  }
  if (event && event->key() == Qt::Key_Shift)
    applyDragModifiers(event->modifiers() & ~Qt::ShiftModifier);
  else if (event && event->key() == Qt::Key_Alt)
    applyDragModifiers(event->modifiers() & ~Qt::AltModifier);
  else if (event && event->key() == Qt::Key_Control)
    applyDragModifiers(event->modifiers() & ~Qt::ControlModifier);
  QGraphicsView::keyReleaseEvent(event);
}

void Canvas::focusOutEvent(QFocusEvent *event) {
  // The Space release would go elsewhere and leave panning stuck on.
  if (spaceHeld_) {
    spaceHeld_ = false;
    viewport()->unsetCursor();
  }
  QGraphicsView::focusOutEvent(event);
}

void Canvas::zoomToFit() {
  QRectF bounds = visibleBounds(documentItems());
  if (bounds.isEmpty()) {
    zoomReset();
    return;
  }
  bounds.adjust(-40, -40, 40, 40);
  fitRectInView(bounds);
  if (currentZoom_ > 1.0) {
    resetTransform();
    currentZoom_ = 1.0;
    centerOn(bounds.center());
    emit zoomChanged(100.0);
    updateTransformHandles();
  }
}

bool Canvas::hasDragInProgress() const {
  return leftButtonDown_ && !ignoreUntilRelease_ &&
         (tempShapeItem_ || currentPath_ || currentStroke_ || lassoDrawing_ ||
          wireTempPath_ || rasterStrokeActive_ || eraserStrokeAction_ ||
          pixelEraseActive_ || trackingSelectionMove_ || drawingArea_ ||
          endDrag_ || lift_.pending || lift_.action ||
          !preTransformStates_.isEmpty());
}

void Canvas::finishHeldGesture() {
  if (!hasDragInProgress())
    return;
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(lastDragPos_),
                      QPointF(viewport()->mapToGlobal(lastDragPos_)),
                      Qt::LeftButton, Qt::NoButton, lastDragModifiers_);
  mouseReleaseEvent(&release);
}

void Canvas::settleSelectionDrag() {
  // Delete, Ctrl+D etc. pressed while the selection is still being dragged:
  // record the drag first, or undo could not put the objects back.
  if (!hasDragInProgress() ||
      (!trackingSelectionMove_ && preTransformStates_.isEmpty()))
    return;
  finishHeldGesture();
  ignoreUntilRelease_ = true;
}

void Canvas::applyDragModifiers(Qt::KeyboardModifiers modifiers) {
  if (!hasDragInProgress() ||
      (!tempShapeItem_ && !trackingSelectionMove_ && !endDrag_))
    return;
  if (trackingSelectionMove_) {
    if (modifiers & Qt::AltModifier)
      viewport()->setCursor(Qt::DragCopyCursor);
    else if (viewport()->cursor().shape() == Qt::DragCopyCursor)
      viewport()->unsetCursor();
  }
  QMouseEvent move(QEvent::MouseMove, QPointF(lastDragPos_),
                   QPointF(viewport()->mapToGlobal(lastDragPos_)), Qt::NoButton,
                   Qt::LeftButton, modifiers);
  mouseMoveEvent(&move);
}

void Canvas::restorePreTransformStates() {
  ItemStore *store = itemStore();
  if (!store)
    return;
  for (const ItemPreTransformState &state :
       std::as_const(preTransformStates_)) {
    QGraphicsItem *item = store->item(state.id);
    if (!item)
      continue;
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      if (text->font() != state.font)
        text->setFont(state.font);
    item->setTransform(state.transform);
    item->setPos(state.pos);
    TransformHandleItem::setGeometry(item, state.geometry);
  }
}

bool Canvas::cancelDrag() {
  if (!hasDragInProgress())
    return false;
  if (ItemStore *store = itemStore()) {
    if (trackingSelectionMove_) {
      for (auto it = selectionMoveStartPositions_.cbegin();
           it != selectionMoveStartPositions_.cend(); ++it)
        if (QGraphicsItem *item = store->item(it.key()))
          item->setPos(it.value());
    }
    restorePreTransformStates();
  }
  trackingSelectionMove_ = false;
  selectionMoveStartPositions_.clear();
  preTransformStates_.clear();
  cancelAttachments();
  cancelEndDrag();
  setAttachHints({});
  cancelAreaDrag();
  placeRegionBar();
  endEraseStroke(true);
  endPixelErase(true);
  endRasterStroke(true);
  delete currentStroke_; // deleting a scene item removes it from the scene
  currentStroke_ = nullptr;

  for (QGraphicsItem **preview :
       {&tempShapeItem_, reinterpret_cast<QGraphicsItem **>(&currentPath_),
        reinterpret_cast<QGraphicsItem **>(&lassoPathItem_),
        reinterpret_cast<QGraphicsItem **>(&wireTempPath_)}) {
    if (*preview) {
      if (scene_)
        scene_->removeItem(*preview);
      delete *preview;
      *preview = nullptr;
    }
  }
  lassoPoints_.clear();
  lassoDrawing_ = false;
  wireSrcElem_ = nullptr;
  wireSrcPin_ = -1;
  pointBuffer_.clear();
  pressureBuffer_.clear();
  pressureCommitted_ = QPainterPath();
  hasActiveSnap_ = false;
  ignoreUntilRelease_ = true;
  if (viewport()->cursor().shape() == Qt::DragCopyCursor)
    viewport()->unsetCursor();
  for (TransformHandleItem *handle : transformHandles_)
    if (handle)
      handle->updateHandles();
  viewport()->update();
  return true;
}

bool Canvas::cancelActiveGesture() {
  if (cancelDrag())
    return true;
  if (!activePathTool_ || !activePathTool_->hasActiveGesture()) {
    return false;
  }
  activePathTool_->cancelGesture();
  return true;
}

Tool *Canvas::pathToolFor(ShapeType shape) {
  if (shape == Bezier) {
    if (!bezierTool_)
      bezierTool_ = std::make_unique<BezierTool>(this);
    return bezierTool_.get();
  }
  if (shape == TextOnPath) {
    if (!textOnPathTool_)
      textOnPathTool_ = std::make_unique<TextOnPathTool>(this);
    return textOnPathTool_.get();
  }
  return nullptr;
}

void Canvas::setBezierTool() {
  cleanupTransientToolState();
  currentShape_ = Bezier;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
  activePathTool_ = pathToolFor(currentShape_);
  if (activePathTool_)
    activePathTool_->activate();
}

void Canvas::setTextOnPathTool() {
  cleanupTransientToolState();
  currentShape_ = TextOnPath;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  if (scene_)
    scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::CrossCursor);
  isPanning_ = false;
  activePathTool_ = pathToolFor(currentShape_);
  if (activePathTool_)
    activePathTool_->activate();
}

void Canvas::setPanTool() {
  cleanupTransientToolState();
  currentShape_ = Pan;
  tempShapeItem_ = nullptr;
  this->setDragMode(QGraphicsView::NoDrag);
  hideEraserPreview();
  scene_->clearSelection();
  if (colorSelectionOverlay_)
    colorSelectionOverlay_->hide();
  setCursor(Qt::OpenHandCursor);
  isPanning_ = false;
}

// New colour for every painted part; translucency is kept unless the picked
// colour is itself translucent.
static auto recolor(const QColor &color) {
  return [color](auto &style) {
    if (style.text.isValid())
      style.text = keepAlpha(color, style.text);
    style.pen.setColor(keepAlpha(color, style.pen.color()));
    if (style.brush.style() != Qt::NoBrush)
      style.brush = makeFillBrush(style.brush.style(),
                                  keepAlpha(color, fillBaseColor(style.brush)));
  };
}

void Canvas::setPenColor(const QColor &color) {
  QColor newColor = color;
  newColor.setAlpha(currentOpacity_);
  currentPen_.setColor(newColor);
  fillBrush_ = makeFillBrush(fillBrush_.style(), newColor);
  if (isSelectionTool()) {
    // Only the hue: the opacity control owns translucency.
    restyleSelection(QString(), recolor(QColor(color.rgb())));
  }
  emit colorChanged(color);
}

void Canvas::setOpacity(int opacity) {
  currentOpacity_ = qBound(0, opacity, 255);
  QColor color = currentPen_.color();
  color.setAlpha(currentOpacity_);
  currentPen_.setColor(color);
  setFillOpacity(fillBrush_, currentOpacity_);
  if (isSelectionTool()) {
    const int alpha = currentOpacity_;
    restyleSelection(QStringLiteral("opacity"), [alpha](Style &style) {
      if (style.picture >= 0) {
        style.picture = alpha / 255.0;
        return;
      }
      auto faded = [alpha](QColor c) {
        c.setAlpha(alpha);
        return c;
      };
      if (style.text.isValid())
        style.text = faded(style.text);
      style.pen.setColor(faded(style.pen.color()));
      if (style.brush.style() != Qt::NoBrush)
        setFillOpacity(style.brush, alpha);
      // A highlighter must stay see-through.
      if (style.highlighter)
        style.pen.setColor(makeHighlighterPen(style.pen).color());
    });
  }
  emit opacityChanged(currentOpacity_);
}

void Canvas::increaseBrushSize() {
  if (currentPen_.width() < MAX_BRUSH_SIZE) {
    const int step =
        qMin(BRUSH_SIZE_STEP, MAX_BRUSH_SIZE - currentPen_.width());
    const int newSize = currentPen_.width() + step;
    currentPen_.setWidth(newSize);
    eraserPen_.setWidth(eraserPen_.width() + step);
    resizeEraserPreview();
    if (isSelectionTool())
      restyleSelection(QStringLiteral("width"), [newSize](Style &style) {
        // Text has no stroke; its pen is left alone.
        if (style.highlighter) {
          QPen base = style.pen;
          base.setWidthF(newSize);
          style.pen.setWidthF(makeHighlighterPen(base).widthF());
        } else if (!style.text.isValid()) {
          style.pen.setWidthF(newSize);
        }
      });
    emit brushSizeChanged(newSize);
  }
}

void Canvas::decreaseBrushSize() {
  if (currentPen_.width() > MIN_BRUSH_SIZE) {
    int newSize = qMax(currentPen_.width() - BRUSH_SIZE_STEP, MIN_BRUSH_SIZE);
    // The same step for both, so growing again restores the eraser's size.
    const int step = currentPen_.width() - newSize;
    currentPen_.setWidth(newSize);
    eraserPen_.setWidth(qMax(eraserPen_.width() - step, MIN_BRUSH_SIZE));
    resizeEraserPreview();
    if (isSelectionTool())
      restyleSelection(QStringLiteral("width"), [newSize](Style &style) {
        // Text has no stroke; its pen is left alone.
        if (style.highlighter) {
          QPen base = style.pen;
          base.setWidthF(newSize);
          style.pen.setWidthF(makeHighlighterPen(base).widthF());
        } else if (!style.text.isValid()) {
          style.pen.setWidthF(newSize);
        }
      });
    emit brushSizeChanged(newSize);
  }
}

static QList<QGraphicsItem *>
withConnectedWires(const QList<QGraphicsItem *> &items);

void Canvas::clearCanvas() {
  if (!scene_ || !layerManager_)
    return;
  resetColorSelection();
  finishInlineEditing();
  abortInProgressDrawing();
  // Everything on unlocked layers that is not locked itself; locks mean
  // "protect this", and the layers themselves are kept.
  QList<QGraphicsItem *> targets;
  for (int i = 0; i < layerManager_->layerCount(); ++i) {
    Layer *layer = layerManager_->layer(i);
    if (!layer || layer->isLocked())
      continue;
    for (QGraphicsItem *item : layer->items())
      if (item && !isItemLocked(item))
        targets.append(item);
  }
  if (targets.isEmpty()) {
    emit statusMessage(tr("Nothing to clear."));
    return;
  }
  if (QMessageBox::question(
          this, tr("Clear Canvas"),
          tr("Remove all %n object(s) from the unlocked layers?\n\nLayers, "
             "locked objects and the base image are kept, and Undo "
             "(Ctrl+Z) brings everything back.",
             nullptr, static_cast<int>(targets.size())),
          QMessageBox::Yes | QMessageBox::No,
          QMessageBox::No) != QMessageBox::Yes)
    return;

  clearTransformHandles();
  targets = withConnectedWires(targets);
  auto composite = std::make_unique<CompositeAction>();
  for (QGraphicsItem *item : targets) {
    if (!item)
      continue;
    if (auto action = prepareDeleteAction(item))
      composite->addAction(std::move(action));
    if (sceneController_) {
      sceneController_->removeItem(item, true);
    } else {
      scene_->removeItem(item);
      onItemRemoved(item);
    }
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
}

void Canvas::resetDocument() {
  if (!scene_)
    return;
  resetColorSelection();
  clearTransformHandles();
  clearArea();
  attach_.reset();
  labelShapes_.clear();
  pageFixed_ = false;
  // Drop in-progress previews first: the teardown below deletes every item,
  // which would leave the active tool holding dangling pointers.
  abortInProgressDrawing();
  eraserStrokeAction_.reset(); // refers to items of the old document

  // Clear undo/redo history first (it may hold references to items); the
  // history is shared with the PDF viewer, so only drop canvas actions.
  if (undoRedoManager_) {
    undoRedoManager_->clearOwnedBy(this);
  } else {
    undoStack_.clear();
    redoStack_.clear();
  }

  // Clear via sceneController if available (handles both store and scene)
  // Don't clear layerManager separately as it would double-delete items
  if (sceneController_) {
    sceneController_->clearAll();
  }

  // Reset layer manager state (recreate default layer)
  if (layerManager_) {
    layerManager_->clear();
  }

  if (backgroundImage_) {
    scene_->removeItem(backgroundImage_);
    delete backgroundImage_;
    backgroundImage_ = nullptr;
  }
  scene_->setBackgroundBrush(backgroundColor_);
  scene_->setProperty("documentBackground", backgroundColor_);
  if (eraserPreview_) {
    eraserPreview_->hide();
  } else {
    eraserPreview_ =
        scene_->addEllipse(0, 0, eraserPen_.width(), eraserPen_.width(),
                           QPen(Qt::gray), QBrush(Qt::NoBrush));
    eraserPreview_->setZValue(1e9); // above all layer content
    eraserPreview_->hide();
  }
}

void Canvas::newCanvas(int width, int height, const QColor &bgColor) {
  if (!scene_)
    return;
  // The caller already confirmed discarding the current document; a second
  // "clear canvas?" prompt whose "No" still resized the canvas made no sense.
  resetDocument();
  currentFilePath_.clear();
  suggestedSavePath_.clear();
  backgroundColor_ = bgColor;
  eraserPen_.setColor(backgroundColor_);
  setPage(QSize(width, height));
  scene_->setBackgroundBrush(backgroundColor_);
  scene_->setProperty("documentBackground", backgroundColor_);
  ensurePenContrast();
  resetTransform();
  currentZoom_ = 1.0;
  emit zoomChanged(100.0);
}

void Canvas::ensurePenContrast() {
  if (backgroundColor_.alpha() == 0)
    return;
  const QColor pen = currentPen_.color();
  const int distance = qAbs(pen.red() - backgroundColor_.red()) +
                       qAbs(pen.green() - backgroundColor_.green()) +
                       qAbs(pen.blue() - backgroundColor_.blue());
  // E.g. the default white pen on a new white canvas: nothing would show.
  if (distance < 96)
    setPenColor(qGray(backgroundColor_.rgb()) > 127 ? QColor(Qt::black)
                                                    : QColor(Qt::white));
}

void Canvas::undoLastAction() {
  if (hasDragInProgress())
    return;
  if (undoRedoManager_) {
    undoRedoManager_->undo();
  } else if (!undoStack_.empty()) {
    std::unique_ptr<Action> lastAction = std::move(undoStack_.back());
    undoStack_.pop_back();
    lastAction->undo();
    redoStack_.push_back(std::move(lastAction));
  }
  updateTransformHandles();
}

void Canvas::redoLastAction() {
  if (hasDragInProgress())
    return;
  if (undoRedoManager_) {
    undoRedoManager_->redo();
  } else if (!redoStack_.empty()) {
    std::unique_ptr<Action> nextAction = std::move(redoStack_.back());
    redoStack_.pop_back();
    nextAction->redo();
    undoStack_.push_back(std::move(nextAction));
  }
  updateTransformHandles();
}

void Canvas::zoomIn() { applyZoom(ZOOM_FACTOR); }
void Canvas::zoomOut() { applyZoom(1.0 / ZOOM_FACTOR); }
void Canvas::zoomReset() {
  // Stay on what is being looked at.
  const QPointF center = mapToScene(viewport()->rect().center());
  updateRoom();
  resetTransform();
  centerOn(center);
  currentZoom_ = 1.0;
  emit zoomChanged(100.0);
  // Keep transform handles at a constant on-screen size after zooming.
  updateTransformHandles();
  if (hasArea())
    placeRegionBar();
}

void Canvas::fitRectInView(const QRectF &rect) {
  updateRoom(rect);
  fitInView(rect, Qt::KeepAspectRatio);
  // fitInView changes the view transform behind applyZoom's back: resync
  // the zoom level (label and min/max limits) and the handle sizes.
  currentZoom_ = transform().m11();
  emit zoomChanged(currentZoom_ * 100.0);
  updateTransformHandles();
  if (hasArea())
    placeRegionBar();
}

void Canvas::applyZoom(double factor) {
  double newZoom = currentZoom_ * factor;
  // Only refuse steps that go further out of range: fitting a tiny or huge
  // image can land outside [MIN_ZOOM, MAX_ZOOM], and zooming back must work.
  if ((factor > 1.0 && newZoom > MAX_ZOOM) ||
      (factor < 1.0 && newZoom < MIN_ZOOM))
    return;
  currentZoom_ = newZoom;
  scale(factor, factor);
  scheduleRoomUpdate();
  emit zoomChanged(currentZoom_ * 100.0);
  // Keep transform handles at a constant on-screen size after zooming.
  updateTransformHandles();
  if (hasArea())
    placeRegionBar();
}

void Canvas::wheelEvent(QWheelEvent *event) {
  if (event->modifiers() & Qt::ControlModifier) {
    // Accumulate high-resolution (trackpad) deltas into standard 120-unit
    // notches, and ignore purely horizontal scrolling.
    wheelZoomAccum_ += event->angleDelta().y();
    while (wheelZoomAccum_ >= 120) {
      wheelZoomAccum_ -= 120;
      zoomIn();
    }
    while (wheelZoomAccum_ <= -120) {
      wheelZoomAccum_ += 120;
      zoomOut();
    }
    event->accept();
  } else if (event->modifiers() & Qt::ShiftModifier) {
    const QPoint angle = event->angleDelta();
    panBy(QPoint((angle.y() ? angle.y() : angle.x()) / 2, 0));
    event->accept();
  } else
    QGraphicsView::wheelEvent(event);
  if (eraserPreview_ && eraserPreview_->isVisible())
    updateEraserPreview(mapToScene(event->position().toPoint()));
}

void Canvas::toggleGrid() {
  showGrid_ = !showGrid_;
  resetCachedContent();
  viewport()->update();
  emit gridVisibilityChanged(showGrid_);
}

void Canvas::toggleFilledShapes() {
  fillShapes_ = !fillShapes_;
  emit filledShapesChanged(fillShapes_);
  // Shapes that are selected change too.
  if (isSelectionTool())
    applyShapeFill(shapeFill_);
}

void Canvas::setFillStyle(Qt::BrushStyle style, bool applyToSelection) {
  setFillBrush(makeFillBrush(style, currentPen_.color()));
  // Change only the style. Each filled shape keeps its own colour, even
  // when the current drawing settings are different.
  if (applyToSelection && isSelectionTool())
    restyleSelection(QString(), [style](Style &part) {
      if (part.takesFill && part.brush.style() != Qt::NoBrush)
        part.brush = makeFillBrush(style, fillBaseColor(part.brush));
    });
}

void Canvas::setFillBrush(const QBrush &brush) {
  fillBrush_ = brush;
  emit fillBrushChanged(fillBrush_);
}

void Canvas::toggleSnapToGrid() {
  snapToGrid_ = !snapToGrid_;
  snapEngine_.setSnapToGridEnabled(snapToGrid_);
  emit snapToGridChanged(snapToGrid_);
}

void Canvas::toggleSnapToObject() {
  snapToObject_ = !snapToObject_;
  snapEngine_.setSnapToObjectEnabled(snapToObject_);
  emit snapToObjectChanged(snapToObject_);
}

void Canvas::toggleRuler() {
  showRuler_ = !showRuler_;
  viewport()->update();
  emit rulerVisibilityChanged(showRuler_);
}

void Canvas::toggleMeasurementTool() {
  measurementToolEnabled_ = !measurementToolEnabled_;
  emit measurementToolChanged(measurementToolEnabled_);
}

void Canvas::togglePressureSensitivity() {
  pressureSensitive_ = !pressureSensitive_;
  emit pressureSensitivityChanged(pressureSensitive_);
}

void Canvas::setBrushTip(const BrushTip &tip) {
  brushTip_ = tip;
  emit brushTipChanged(brushTip_);
}

void Canvas::setItemsLocked(const QList<ItemId> &ids, bool locked) {
  ItemStore *store = itemStore();
  if (!store)
    return;
  for (const ItemId &id : ids) {
    QGraphicsItem *item = store->item(id);
    if (!item)
      continue;
    item->setData(0, locked ? QVariant(QStringLiteral("locked")) : QVariant());
    if (locked)
      item->setSelected(false);
    // Items on a locked layer stay pinned by the layer lock.
    const bool interactive = !locked && !isItemLocked(item);
    item->setFlag(QGraphicsItem::ItemIsMovable, interactive);
    item->setFlag(QGraphicsItem::ItemIsSelectable, interactive);
  }
}

void Canvas::recordLockChange(const QList<ItemId> &ids, bool locked) {
  if (ids.isEmpty())
    return;
  setItemsLocked(ids, locked);
  // Locks are saved in the project, so this is an undoable edit.
  QPointer<Canvas> self(this);
  addAction(std::make_unique<CallbackAction>(
      locked ? tr("Lock") : tr("Unlock"),
      [self, ids, locked]() {
        if (self)
          self->setItemsLocked(ids, !locked);
      },
      [self, ids, locked]() {
        if (self)
          self->setItemsLocked(ids, locked);
      }));
  emit canvasModified();
}

void Canvas::lockSelectedItems() {
  settleSelectionDrag();
  if (!scene_ || !itemStore())
    return;
  QList<ItemId> ids;
  for (QGraphicsItem *item : scene_->selectedItems()) {
    if (!item || item == eraserPreview_ || item == backgroundImage_ ||
        item == colorSelectionOverlay_ ||
        item->type() == TransformHandleItem::Type)
      continue;
    const ItemId id = itemStore()->idForItem(item);
    if (id.isValid())
      ids.append(id);
  }
  clearTransformHandles();
  recordLockChange(ids, true);
  scene_->clearSelection();
}

void Canvas::unlockSelectedItems() {
  if (!scene_ || !itemStore())
    return;
  // Unlock all locked objects (they cannot be selected while locked).
  QList<ItemId> ids;
  for (QGraphicsItem *item : scene_->items()) {
    if (!item || item->parentItem() || item == eraserPreview_ ||
        item == backgroundImage_ || item == colorSelectionOverlay_)
      continue;
    if (item->data(0).toString() != QLatin1String("locked"))
      continue;
    const ItemId id = itemStore()->idForItem(item);
    if (id.isValid())
      ids.append(id);
  }
  if (ids.isEmpty()) {
    emit statusMessage(tr("No locked objects."));
    return;
  }
  recordLockChange(ids, false);
}

void Canvas::moveToLayerIndex(const ItemId &id, int index) {
  Layer *layer = layerManager_ ? layerManager_->findLayerForItem(id) : nullptr;
  if (!layer || index < 0)
    return;
  const int current = layer->indexOfItem(id);
  const int target = qMin(index, layer->itemCount() - 1);
  if (current >= 0 && current != target) {
    layer->moveItem(current, target);
    emit layerManager_->itemOrderChanged();
  }
}

void Canvas::groupSelectedItems() {
  settleSelectionDrag();
  if (!scene_)
    return;
  QList<QGraphicsItem *> selectedItems = withLabels(scene_->selectedItems());

  // Need at least 2 items to group
  if (selectedItems.size() < 2)
    return;

  // Filter out items that shouldn't be grouped
  QList<QGraphicsItem *> itemsToGroup;
  for (QGraphicsItem *item : selectedItems) {
    if (!item)
      continue;
    if (item == eraserPreview_ || item == backgroundImage_ ||
        item == colorSelectionOverlay_)
      continue;
    // Skip transform handles
    if (dynamic_cast<TransformHandleItem *>(item))
      continue;
    // Wires are routed in scene coordinates from their pins; inside a group
    // they would be offset by it. They stay top-level and follow grouped
    // elements instead.
    if (item->type() == WireItem::Type)
      continue;
    itemsToGroup.append(item);
  }

  if (itemsToGroup.size() < 2)
    return;

  // Bottom of the stack first (the selection comes in no particular order),
  // so that undo can put each object back exactly where it was.
  std::sort(itemsToGroup.begin(), itemsToGroup.end(),
            [](const QGraphicsItem *a, const QGraphicsItem *b) {
              return a->zValue() < b->zValue();
            });

  // Clear transform handles before grouping
  clearTransformHandles();

  ItemStore *store = itemStore();
  SceneController *controller = sceneController_;
  QList<ItemId> itemIds;
  QList<QPointF> originalPositions;
  QHash<QString, QUuid> originalLayerIds;
  QHash<QString, int> originalIndices;
  // (originalIndices only places the group itself; on undo GroupAction puts
  // the members back where they were.)
  QUuid targetLayerId;
  if (store) {
    for (QGraphicsItem *item : itemsToGroup) {
      ItemId id = store->idForItem(item);
      if (!id.isValid()) {
        id = registerItem(item);
      }
      if (id.isValid()) {
        itemIds.append(id);
        originalPositions.append(item->scenePos());
        if (layerManager_) {
          if (Layer *layer = layerManager_->findLayerForItem(id)) {
            originalLayerIds.insert(id.toString(), layer->id());
            originalIndices.insert(id.toString(), layer->indexOfItem(id));
            targetLayerId = layer->id(); // the topmost member's wins
          }
        }
      }
    }
  }

  // The group takes the place of its topmost member.
  int groupIndex = -1;
  if (layerManager_ && !targetLayerId.isNull()) {
    int below = 0;
    for (auto it = originalIndices.cbegin(); it != originalIndices.cend();
         ++it) {
      if (originalLayerIds.value(it.key()) == targetLayerId) {
        ++below;
        groupIndex = qMax(groupIndex, it.value());
      }
    }
    groupIndex -= below - 1;
  }

  // Create the group
  QGraphicsItemGroup *group = new QGraphicsItemGroup();

  // Remove items from scene and add to group
  for (QGraphicsItem *item : itemsToGroup) {
    if (layerManager_) {
      if (Layer *layer = layerManager_->findLayerForItem(item)) {
        layer->removeItem(item);
      }
    }
    item->setSelected(false); // or it keeps its outline inside the group
    scene_->removeItem(item);
    // The group carries the layer's opacity.
    item->setOpacity(Layer::ownOpacity(item));
    group->addToGroup(item);
  }

  // Add group to scene (register with controller if available)
  ItemId groupId;
  if (controller) {
    Layer *targetLayer = nullptr;
    if (layerManager_ && !targetLayerId.isNull()) {
      targetLayer = layerManager_->layer(targetLayerId);
    }
    groupId = controller->addItem(group, targetLayer);
  } else {
    scene_->addItem(group);
  }
  group->setFlags(QGraphicsItem::ItemIsSelectable |
                  QGraphicsItem::ItemIsMovable);
  // Layer::addItem does not stack the new item; without this the group sat
  // at z = 0, underneath every lower layer.
  if (layerManager_) {
    moveToLayerIndex(groupId, groupIndex);
    layerManager_->updateLayerZOrder();
  }

  // Create undo action
  if (store && groupId.isValid() && !itemIds.isEmpty()) {
    auto onAdd = [this, store, targetLayerId, originalLayerIds, groupId,
                  groupIndex](QGraphicsItem *item) {
      if (!layerManager_ || !store || !item) {
        return;
      }
      ItemId id = store->idForItem(item);
      if (!id.isValid()) {
        return;
      }

      QUuid layerId = targetLayerId;
      if (originalLayerIds.contains(id.toString())) {
        layerId = originalLayerIds.value(id.toString());
      }

      if (!layerId.isNull()) {
        if (Layer *layer = layerManager_->layer(layerId)) {
          layer->addItem(id, store);
          if (id == groupId)
            moveToLayerIndex(id, groupIndex);
          layerManager_->updateLayerZOrder();
          return;
        }
      }
      layerManager_->addItemToActiveLayer(item);
    };
    auto onRemove = [this, store](QGraphicsItem *item) {
      if (!layerManager_ || !store || !item) {
        return;
      }
      // It may be about to become a group member.
      item->setOpacity(Layer::ownOpacity(item));
      ItemId id = store->idForItem(item);
      if (!id.isValid()) {
        return;
      }
      if (Layer *layer = layerManager_->findLayerForItem(id)) {
        layer->removeItem(id);
      }
    };

    auto action = std::make_unique<GroupAction>(
        groupId, itemIds, store, originalPositions, onAdd, onRemove);
    addAction(std::move(action));
  } else {
    qWarning() << "Cannot create GroupAction without ItemStore";
  }

  // Select the new group
  scene_->clearSelection();
  group->setSelected(true);
}

void Canvas::ungroupSelectedItems() {
  settleSelectionDrag();
  if (!scene_)
    return;
  QList<QGraphicsItem *> selectedItems = scene_->selectedItems();

  // Clear transform handles before ungrouping
  clearTransformHandles();

  ItemStore *store = itemStore();
  for (QGraphicsItem *item : selectedItems) {
    QGraphicsItemGroup *group = dynamic_cast<QGraphicsItemGroup *>(item);
    if (!group || Attachments::asConnector(group).head)
      continue; // an arrow is one object, not a group to take apart

    // Get all children of the group
    QList<QGraphicsItem *> childItems = group->childItems();
    if (childItems.isEmpty())
      continue;

    // Store scene positions before ungrouping
    QList<QPointF> scenePositions;
    for (QGraphicsItem *child : childItems) {
      scenePositions.append(child->scenePos());
    }

    // Store group position for undo
    QPointF groupPosition = group->pos();
    QUuid groupLayerId;
    int groupIndex = -1;
    if (layerManager_) {
      if (Layer *layer = layerManager_->findLayerForItem(group)) {
        groupLayerId = layer->id();
        groupIndex =
            layer->indexOfItem(store ? store->idForItem(group) : ItemId());
        layer->removeItem(group);
      }
    }

    // Remove group from scene
    scene_->removeItem(group);

    // Remove items from group and add to scene
    for (int i = 0; i < childItems.size(); ++i) {
      QGraphicsItem *child = childItems[i];
      group->removeFromGroup(child);
      scene_->addItem(child);
      child->setPos(scenePositions[i]);
      // Only toggle interaction: replacing all flags would drop e.g.
      // ItemSendsGeometryChanges that circuit elements need for wires.
      const bool interactiveChild =
          child->data(0).toString() != QLatin1String("locked");
      child->setFlag(QGraphicsItem::ItemIsSelectable, interactiveChild);
      child->setFlag(QGraphicsItem::ItemIsMovable, interactiveChild);
      child->setSelected(true);
      // Register directly with the store: Canvas::registerItem would drop
      // the child into the *active* layer instead of the group's layer.
      ItemId childId = store ? store->idForItem(child) : ItemId();
      if (store && !childId.isValid())
        childId = store->registerItem(child);
      if (layerManager_ && !groupLayerId.isNull()) {
        if (Layer *layer = layerManager_->layer(groupLayerId)) {
          if (childId.isValid()) {
            layer->addItem(childId, store);
            if (groupIndex >= 0)
              moveToLayerIndex(childId, groupIndex + i);
          } else {
            layer->addItem(child);
          }
        }
      }
    }

    // Create undo action
    if (store) {
      ItemId groupId = store->idForItem(group);
      QList<ItemId> itemIds;
      for (QGraphicsItem *child : childItems) {
        ItemId id = store->idForItem(child);
        if (!id.isValid()) {
          id = registerItem(child);
        }
        if (id.isValid()) {
          itemIds.append(id);
        }
      }
      if (groupId.isValid() && !itemIds.isEmpty()) {
        auto onAdd = [this, store, groupLayerId, groupId, itemIds,
                      groupIndex](QGraphicsItem *graphicsItem) {
          if (!layerManager_ || !store || !graphicsItem) {
            return;
          }
          ItemId id = store->idForItem(graphicsItem);
          if (!id.isValid()) {
            return;
          }
          if (!groupLayerId.isNull()) {
            if (Layer *layer = layerManager_->layer(groupLayerId)) {
              layer->addItem(id, store);
              if (groupIndex >= 0)
                moveToLayerIndex(id, id == groupId
                                         ? groupIndex
                                         : groupIndex + itemIds.indexOf(id));
              layerManager_->updateLayerZOrder();
              return;
            }
          }
          layerManager_->addItemToActiveLayer(graphicsItem);
        };
        auto onRemove = [this, store](QGraphicsItem *graphicsItem) {
          if (!layerManager_ || !store || !graphicsItem) {
            return;
          }
          // It may become a group member again.
          graphicsItem->setOpacity(Layer::ownOpacity(graphicsItem));
          ItemId id = store->idForItem(graphicsItem);
          if (!id.isValid()) {
            return;
          }
          if (Layer *layer = layerManager_->findLayerForItem(id)) {
            layer->removeItem(id);
          }
        };

        auto action = std::make_unique<UngroupAction>(
            groupId, itemIds, store, groupPosition, onAdd, onRemove);
        addAction(std::move(action));
      } else {
        qWarning() << "Cannot create UngroupAction without valid IDs";
      }
    } else {
      qWarning() << "Cannot create UngroupAction without ItemStore";
    }
  }
  // Former children keep their group-local z (about 0, i.e. the bottom of
  // the stack); give them proper layer z-values.
  if (layerManager_)
    layerManager_->updateLayerZOrder();
}

void Canvas::bringToFront() {
  settleSelectionDrag();
  if (!scene_ || !layerManager_)
    return;
  ItemStore *store = itemStore();
  if (!store)
    return;

  QList<QGraphicsItem *> selected = withLabels(scene_->selectedItems());
  if (selected.isEmpty())
    return;

  // Collect items with their current indices, grouped by layer
  struct ItemInfo {
    ItemId id;
    Layer *layer;
    int oldIndex;
  };
  QList<ItemInfo> items;
  for (QGraphicsItem *item : selected) {
    ItemId id = store->idForItem(item);
    if (!id.isValid())
      continue;
    Layer *layer = layerManager_->findLayerForItem(id);
    if (!layer)
      continue;
    // Items already on top move too: leaving them behind would put the rest
    // of the selection above them.
    items.append({id, layer, layer->indexOfItem(id)});
  }
  // Nothing to do in a layer whose selection already is its topmost block.
  QHash<Layer *, int> count, lowest;
  for (const ItemInfo &info : items) {
    ++count[info.layer];
    lowest[info.layer] =
        qMin(info.oldIndex, lowest.value(info.layer, info.oldIndex));
  }
  items.removeIf([&](const ItemInfo &info) {
    return lowest.value(info.layer) ==
           info.layer->itemCount() - count.value(info.layer);
  });
  if (items.isEmpty())
    return;

  // Sort by current index ascending — process lowest first so higher indices
  // stay valid
  std::sort(items.begin(), items.end(),
            [](const ItemInfo &a, const ItemInfo &b) {
              return a.oldIndex < b.oldIndex;
            });

  auto composite = std::make_unique<CompositeAction>();
  for (const auto &info : items) {
    int currentIdx = info.layer->indexOfItem(info.id);
    int newIdx = info.layer->itemCount() - 1;
    if (currentIdx == newIdx)
      continue;
    layerManager_->moveItemToTop(info.id);
    composite->addAction(std::make_unique<ReorderAction>(
        info.id, info.layer->id(), currentIdx, info.layer->itemCount() - 1,
        layerManager_));
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
}

void Canvas::bringForward() {
  settleSelectionDrag();
  if (!scene_ || !layerManager_)
    return;
  ItemStore *store = itemStore();
  if (!store)
    return;

  QList<QGraphicsItem *> selected = withLabels(scene_->selectedItems());
  if (selected.isEmpty())
    return;

  struct ItemInfo {
    ItemId id;
    Layer *layer;
    int oldIndex;
  };
  QList<ItemInfo> items;
  // Selected items that can't move; a selected item right behind one of
  // them must not jump over it (that just swapped two selected items).
  QSet<ItemId> blocked;
  for (QGraphicsItem *item : selected) {
    ItemId id = store->idForItem(item);
    if (!id.isValid())
      continue;
    Layer *layer = layerManager_->findLayerForItem(id);
    if (!layer)
      continue;
    int idx = layer->indexOfItem(id);
    if (idx < layer->itemCount() - 1) {
      items.append({id, layer, idx});
    } else {
      blocked.insert(id); // already on top
    }
  }
  if (items.isEmpty())
    return;

  // Process from highest index down to avoid invalidating lower indices
  std::sort(items.begin(), items.end(),
            [](const ItemInfo &a, const ItemInfo &b) {
              return a.oldIndex > b.oldIndex;
            });

  auto composite = std::make_unique<CompositeAction>();
  for (const auto &info : items) {
    int currentIdx = info.layer->indexOfItem(info.id);
    if (currentIdx >= info.layer->itemCount() - 1)
      continue;
    const ItemId neighbour = info.layer->itemIds().value(currentIdx + 1);
    if (blocked.contains(neighbour)) {
      blocked.insert(info.id);
      continue;
    }
    layerManager_->moveItemUp(info.id);
    composite->addAction(std::make_unique<ReorderAction>(
        info.id, info.layer->id(), currentIdx, currentIdx + 1, layerManager_));
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
}

void Canvas::sendBackward() {
  settleSelectionDrag();
  if (!scene_ || !layerManager_)
    return;
  ItemStore *store = itemStore();
  if (!store)
    return;

  QList<QGraphicsItem *> selected = withLabels(scene_->selectedItems());
  if (selected.isEmpty())
    return;

  struct ItemInfo {
    ItemId id;
    Layer *layer;
    int oldIndex;
  };
  QList<ItemInfo> items;
  // Selected items that can't move; a selected item right behind one of
  // them must not jump over it (that just swapped two selected items).
  QSet<ItemId> blocked;
  for (QGraphicsItem *item : selected) {
    ItemId id = store->idForItem(item);
    if (!id.isValid())
      continue;
    Layer *layer = layerManager_->findLayerForItem(id);
    if (!layer)
      continue;
    int idx = layer->indexOfItem(id);
    if (idx > 0) {
      items.append({id, layer, idx});
    } else {
      blocked.insert(id); // already at the bottom
    }
  }
  if (items.isEmpty())
    return;

  // Process from lowest index up to avoid invalidating higher indices
  std::sort(items.begin(), items.end(),
            [](const ItemInfo &a, const ItemInfo &b) {
              return a.oldIndex < b.oldIndex;
            });

  auto composite = std::make_unique<CompositeAction>();
  for (const auto &info : items) {
    int currentIdx = info.layer->indexOfItem(info.id);
    if (currentIdx <= 0)
      continue;
    const ItemId neighbour = info.layer->itemIds().value(currentIdx - 1);
    if (blocked.contains(neighbour)) {
      blocked.insert(info.id);
      continue;
    }
    layerManager_->moveItemDown(info.id);
    composite->addAction(std::make_unique<ReorderAction>(
        info.id, info.layer->id(), currentIdx, currentIdx - 1, layerManager_));
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
}

void Canvas::sendToBack() {
  settleSelectionDrag();
  if (!scene_ || !layerManager_)
    return;
  ItemStore *store = itemStore();
  if (!store)
    return;

  QList<QGraphicsItem *> selected = withLabels(scene_->selectedItems());
  if (selected.isEmpty())
    return;

  struct ItemInfo {
    ItemId id;
    Layer *layer;
    int oldIndex;
  };
  QList<ItemInfo> items;
  for (QGraphicsItem *item : selected) {
    ItemId id = store->idForItem(item);
    if (!id.isValid())
      continue;
    Layer *layer = layerManager_->findLayerForItem(id);
    if (!layer)
      continue;
    // Items already at the bottom move too (see bringToFront()).
    items.append({id, layer, layer->indexOfItem(id)});
  }
  QHash<Layer *, int> count, highest;
  for (const ItemInfo &info : items) {
    ++count[info.layer];
    highest[info.layer] = qMax(info.oldIndex, highest.value(info.layer, 0));
  }
  items.removeIf([&](const ItemInfo &info) {
    return highest.value(info.layer) == count.value(info.layer) - 1;
  });
  if (items.isEmpty())
    return;

  // Sort by index descending — process highest first so lower indices stay
  // valid
  std::sort(items.begin(), items.end(),
            [](const ItemInfo &a, const ItemInfo &b) {
              return a.oldIndex > b.oldIndex;
            });

  auto composite = std::make_unique<CompositeAction>();
  for (const auto &info : items) {
    int currentIdx = info.layer->indexOfItem(info.id);
    if (currentIdx == 0)
      continue;
    layerManager_->moveItemToBottom(info.id);
    composite->addAction(std::make_unique<ReorderAction>(
        info.id, info.layer->id(), currentIdx, 0, layerManager_));
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
}

QString Canvas::calculateDistance(const QPointF &p1, const QPointF &p2) const {
  qreal dx = p2.x() - p1.x();
  qreal dy = p2.y() - p1.y();
  qreal distance = std::sqrt(dx * dx + dy * dy);
  return QString("%1 px").arg(QString::number(distance, 'f', 1));
}

void Canvas::drawForeground(QPainter *painter, const QRectF &rect) {
  QGraphicsView::drawForeground(painter, rect);

  // Draw snap guide lines
  if (hasActiveSnap_ &&
      (lastSnapResult_.snappedX || lastSnapResult_.snappedY)) {
    painter->save();
    QPen guidePen(QColor(0, 180, 255, 180), 0);
    guidePen.setStyle(Qt::DashLine);
    painter->setPen(guidePen);

    if (lastSnapResult_.snappedX) {
      painter->drawLine(QPointF(lastSnapResult_.guideX, rect.top()),
                        QPointF(lastSnapResult_.guideX, rect.bottom()));
    }
    if (lastSnapResult_.snappedY) {
      painter->drawLine(QPointF(rect.left(), lastSnapResult_.guideY),
                        QPointF(rect.right(), lastSnapResult_.guideY));
    }
    painter->restore();
  }

  if (pageFixed_) {
    // What hangs off the page is veiled, as it is not exported. The handles
    // stay clear.
    QPainterPath off, page;
    off.addRect(rect);
    page.addRect(scene_->sceneRect());
    off = off.subtracted(page);
    for (const TransformHandleItem *handle : std::as_const(transformHandles_))
      off = off.subtracted(handle->mapToScene(handle->shape()));
    painter->fillPath(off, QColor(72, 76, 84, 215));
  }

  drawArea(painter);
  drawConnectorOverlay(painter);
  drawFound(painter);

  if (showRuler_) {
    drawRuler(painter, rect);
  }
}

void Canvas::drawRuler(QPainter *painter, const QRectF & /*rect*/) {
  // Drawn in viewport pixels so it keeps its size and stays readable at
  // every zoom level; only the numbers are in scene units.
  const QRect view = viewport()->rect();
  const QTransform toView = viewportTransform();
  const qreal zoom = qMax<qreal>(qAbs(toView.m11()), 1e-6);
  const QRectF sceneView = mapToScene(view).boundingRect();

  // Minor ticks at least ~8 px apart, on a 1-2-5 progression; labels on
  // every major tick (5 or 10 minor steps).
  qreal minorStep = 1.0;
  for (qreal decade = 1e-3; decade < 1e7; decade *= 10.0) {
    bool found = false;
    for (qreal factor : {1.0, 2.0, 5.0}) {
      if (decade * factor * zoom >= 8.0) {
        minorStep = decade * factor;
        found = true;
        break;
      }
    }
    if (found)
      break;
  }
  const bool twoStep = qFuzzyCompare(
      minorStep / std::pow(10.0, std::floor(std::log10(minorStep))), 2.0);
  const int ticksPerMajor = twoStep ? 5 : 10;

  painter->save();
  painter->resetTransform();
  const QColor background(50, 50, 50, 220);
  painter->fillRect(QRect(0, 0, view.width(), RULER_SIZE), background);
  painter->fillRect(QRect(0, 0, RULER_SIZE, view.height()), background);
  painter->setPen(QPen(QColor(235, 235, 235), 1));
  QFont rulerFont;
  rulerFont.setPixelSize(9);
  painter->setFont(rulerFont);
  auto label = [](qreal v) {
    return qFuzzyIsNull(v - std::round(v)) ? QString::number(qRound64(v))
                                           : QString::number(v, 'g', 4);
  };

  const qint64 firstX =
      static_cast<qint64>(std::floor(sceneView.left() / minorStep));
  const qint64 lastX =
      static_cast<qint64>(std::ceil(sceneView.right() / minorStep));
  for (qint64 i = firstX; i <= lastX; ++i) {
    const qreal x = i * minorStep;
    const qreal vx = toView.map(QPointF(x, 0)).x();
    if (vx < RULER_SIZE || vx > view.width())
      continue;
    const bool major = i % ticksPerMajor == 0;
    const int tick = major ? RULER_SIZE * 6 / 10 : RULER_SIZE * 3 / 10;
    painter->drawLine(QPointF(vx, RULER_SIZE - tick), QPointF(vx, RULER_SIZE));
    if (major)
      painter->drawText(QPointF(vx + 2, RULER_SIZE * 0.45), label(x));
  }
  const qint64 firstY =
      static_cast<qint64>(std::floor(sceneView.top() / minorStep));
  const qint64 lastY =
      static_cast<qint64>(std::ceil(sceneView.bottom() / minorStep));
  for (qint64 i = firstY; i <= lastY; ++i) {
    const qreal y = i * minorStep;
    const qreal vy = toView.map(QPointF(0, y)).y();
    if (vy < RULER_SIZE || vy > view.height())
      continue;
    const bool major = i % ticksPerMajor == 0;
    const int tick = major ? RULER_SIZE * 6 / 10 : RULER_SIZE * 3 / 10;
    painter->drawLine(QPointF(RULER_SIZE - tick, vy), QPointF(RULER_SIZE, vy));
    if (major) {
      painter->save();
      painter->translate(RULER_SIZE * 0.4, vy + 2);
      painter->rotate(90);
      painter->drawText(0, 0, label(y));
      painter->restore();
    }
  }
  painter->fillRect(QRect(0, 0, RULER_SIZE, RULER_SIZE),
                    QColor(70, 70, 70, 230));
  painter->restore();
}

QPointF Canvas::snapToGridPoint(const QPointF &point) const {
  if (!snapToGrid_)
    return point;

  qreal x = qRound(point.x() / GRID_SIZE) * GRID_SIZE;
  qreal y = qRound(point.y() / GRID_SIZE) * GRID_SIZE;
  return QPointF(x, y);
}

QPointF Canvas::snapPoint(const QPointF &point,
                          const QSet<QGraphicsItem *> &excludeItems) {
  if (!snapToGrid_ && !snapToObject_) {
    hasActiveSnap_ = false;
    return point;
  }

  // Build exclude set: always exclude helper items
  QSet<QGraphicsItem *> exclude = excludeItems;
  if (eraserPreview_)
    exclude.insert(eraserPreview_);
  if (backgroundImage_)
    exclude.insert(backgroundImage_);
  if (colorSelectionOverlay_)
    exclude.insert(colorSelectionOverlay_);
  if (tempShapeItem_)
    exclude.insert(tempShapeItem_);
  for (TransformHandleItem *h : transformHandles_) {
    if (h)
      exclude.insert(h);
  }

  // Only document objects are snap targets: tool previews, anchor markers
  // and overlays are not in the item store (the Bezier preview segment
  // made the next point stick to the cursor's last position).
  QList<QGraphicsItem *> candidates;
  if (scene_) {
    ItemStore *store = itemStore();
    for (QGraphicsItem *item : scene_->items()) {
      if (!store || item->parentItem() || store->idForItem(item).isValid())
        candidates.append(item);
    }
  }
  // The snap distance is meant in screen pixels: 10 scene px is 80 px on
  // screen at 800% and 1 px at 10%.
  constexpr qreal kSnapScreenPixels = 10.0;
  snapEngine_.setSnapThreshold(kSnapScreenPixels /
                               qMax<qreal>(currentZoom_, 0.01));
  SnapResult result = snapEngine_.snap(point, candidates, exclude);
  // "Snap to grid" means always on the grid: the capture distance is only for
  // objects (zoomed in, it is narrower than half a grid cell).
  if (snapToGrid_) {
    const QPointF grid = snapToGridPoint(point);
    if (!result.snappedX)
      result.snappedPoint.setX(grid.x());
    if (!result.snappedY)
      result.snappedPoint.setY(grid.y());
  }
  lastSnapResult_ = result;
  hasActiveSnap_ = result.snappedX || result.snappedY;

  if (hasActiveSnap_)
    viewport()->update();

  return result.snappedPoint;
}

QPointF Canvas::calculateSmartDuplicateOffset() const {
  if (!scene_)
    return QPointF(GRID_SIZE, GRID_SIZE);
  // Calculate smart offset based on selected items and available space
  QList<QGraphicsItem *> selected = scene_->selectedItems();
  if (selected.isEmpty())
    return QPointF(GRID_SIZE, GRID_SIZE);

  // Get bounding rect of selected items
  QRectF boundingRect;
  for (QGraphicsItem *item : selected) {
    if (!item)
      continue;
    if (item != eraserPreview_ && item != backgroundImage_ &&
        item != colorSelectionOverlay_) {
      if (boundingRect.isEmpty()) {
        boundingRect = item->sceneBoundingRect();
      } else {
        boundingRect = boundingRect.united(item->sceneBoundingRect());
      }
    }
  }

  // Use grid-aligned offset that's at least as large as the item + some padding
  qreal gridSize = static_cast<qreal>(GRID_SIZE);
  qreal offsetX =
      std::max(gridSize, std::ceil(boundingRect.width() / gridSize) * gridSize +
                             gridSize);
  qreal offsetY = gridSize;

  // If the copy would leave the page (or the view), move down instead
  const qreal edge =
      pageFixed_ ? scene_->sceneRect().right()
                 : mapToScene(viewport()->rect()).boundingRect().right();
  if (boundingRect.right() + offsetX > edge) {
    offsetX = gridSize;
    offsetY = std::max(gridSize,
                       std::ceil(boundingRect.height() / gridSize) * gridSize +
                           gridSize);
  }

  return QPointF(offsetX, offsetY);
}

void Canvas::deselectAll() {
  if (!scene_)
    return;
  resetColorSelection();
  clearArea();
  scene_->clearSelection();
  clearTransformHandles();
  viewport()->update();
}

// Select many items with a single selectionChanged: every setSelected() call
// would otherwise refresh the handles and the layer panel for the whole
// selection, which made Select All on a large drawing grind for minutes.
template <typename Fn> static void selectInBatch(QGraphicsScene *scene, Fn fn) {
  if (!scene)
    return;
  const bool wasBlocked = scene->blockSignals(true);
  fn();
  scene->blockSignals(wasBlocked);
  emit scene->selectionChanged();
}

void Canvas::selectAll() {
  if (!scene_)
    return;
  selectInBatch(scene_, [this]() {
    for (auto item : scene_->items())
      if (item && item != eraserPreview_ && item != backgroundImage_ &&
          item != colorSelectionOverlay_ && item != currentPath_ &&
          item != tempShapeItem_ && item->isVisible() &&
          (item->flags() & QGraphicsItem::ItemIsSelectable))
        item->setSelected(true);
  });
}

// Removing a circuit element must take its wires along: a wire left behind
// would keep pointing at the vanished pins. Both go into the same undo step.
static QList<QGraphicsItem *>
withConnectedWires(const QList<QGraphicsItem *> &items) {
  QList<QGraphicsItem *> result = items;
  for (QGraphicsItem *item : items) {
    if (auto *elem = dynamic_cast<ElectronicsElementItem *>(item)) {
      for (WireItem *wire : elem->connectedWires()) {
        if (wire && wire->scene() && !result.contains(wire))
          result.append(wire);
      }
    }
  }
  return result;
}

void Canvas::deleteSelectedItems() {
  if (hasArea()) {
    runAreaCommand(RegionBar::Command::Erase);
    return;
  }
  settleSelectionDrag();
  if (!scene_)
    return;
  deleteItems(scene_->selectedItems());
}

void Canvas::deleteItems(const QList<QGraphicsItem *> &items) {
  clearTransformHandles();
  // A copy, since the selection changes along the way
  const QList<QGraphicsItem *> doomed = withConnectedWires(withLabels(items));
  auto composite = std::make_unique<CompositeAction>();
  for (QGraphicsItem *item : doomed) {
    if (!item)
      continue;
    if (item != eraserPreview_ && item != backgroundImage_ &&
        item != colorSelectionOverlay_) {
      auto action = prepareDeleteAction(item);
      if (action) {
        composite->addAction(std::move(action));
      }
      if (sceneController_) {
        sceneController_->removeItem(item, true);
      } else {
        scene_->removeItem(item);
        onItemRemoved(item);
      }
    }
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }
}

QList<QGraphicsItem *>
Canvas::addWireCopies(const QJsonArray &array,
                      const QList<QGraphicsItem *> &copies) {
  QHash<QString, ElectronicsElementItem *> elements;
  QList<QJsonObject> wires;
  int next = 0;
  for (const QJsonValue &value : array) {
    const QJsonObject obj = value.toObject();
    if (obj["type"].toString() == QLatin1String("wire"))
      wires.append(obj);
    else if (next < copies.size())
      mapElementKeys(obj, copies.at(next++), elements);
  }
  QList<QGraphicsItem *> added;
  if (next != copies.size() || next != array.size() - wires.size())
    return added; // an object was not recreated: ends can't be matched
  for (const QJsonObject &obj : std::as_const(wires)) {
    ElectronicsElementItem *source = elements.value(obj["srcKey"].toString());
    ElectronicsElementItem *dest = elements.value(obj["dstKey"].toString());
    if (!source || !dest)
      continue; // only one end was copied
    auto *wire = new WireItem(source, obj["srcPin"].toInt(), dest,
                              obj["dstPin"].toInt());
    scene_->addItem(wire);
    wire->updatePath();
    added.append(wire);
  }
  return added;
}

// The save dialog's overwrite check only saw the name as typed; when an
// extension is appended afterwards, ask again if that file already exists.
// Returns an empty string if the user declined.
static QString withSuffixConfirmed(QWidget *parent, const QString &chosen,
                                   const QString &finalName) {
  if (finalName != chosen && QFileInfo::exists(finalName) &&
      QMessageBox::question(
          parent, QObject::tr("Replace File"),
          QObject::tr("\"%1\" already exists. Do you want to replace it?")
              .arg(QFileInfo(finalName).fileName()),
          QMessageBox::Yes | QMessageBox::Cancel,
          QMessageBox::Cancel) != QMessageBox::Yes)
    return QString();
  return finalName;
}

void Canvas::duplicateSelectedItems() {
  if (hasArea()) {
    runAreaCommand(RegionBar::Command::Duplicate);
    return;
  }
  settleSelectionDrag();
  if (!scene_)
    return;
  if (!activeLayerAcceptsNewItems())
    return;
  // A whole number of grid steps, applied to every object alike: snapping
  // each position on its own would rearrange the copies.
  const QPointF offset = calculateSmartDuplicateOffset();
  QList<QGraphicsItem *> selectedItems = scene_->selectedItems();
  selectedItems.removeAll(eraserPreview_);
  selectedItems.removeAll(backgroundImage_);
  selectedItems.removeAll(colorSelectionOverlay_);
  selectedItems = withLabels(selectedItems);
  // Clone through the project format: it covers every savable item type
  // (images, nested groups, Mermaid, diagram elements, brush strokes...).
  const QJsonArray array = serializeForCopy(selectedItems);
  QList<QGraphicsItem *> newItems = deserializeCopies(array);
  if (newItems.isEmpty())
    return; // keep the current selection when nothing could be duplicated
  auto composite = std::make_unique<CompositeAction>();
  for (QGraphicsItem *newItem : std::as_const(newItems)) {
    newItem->setPos(newItem->pos() + offset);
    scene_->addItem(newItem);
    if (auto action = prepareDrawAction(newItem))
      composite->addAction(std::move(action));
  }
  const QList<QGraphicsItem *> wires = addWireCopies(array, newItems);
  for (QGraphicsItem *wire : wires) {
    if (auto action = prepareDrawAction(wire))
      composite->addAction(std::move(action));
  }
  newItems.append(wires);
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
  scene_->clearSelection();
  for (auto i : newItems)
    if (i)
      i->setSelected(true);
}

void Canvas::saveToFile() {
  // Commit text still open in an inline editor, or it would be saved
  // (or exported) without what the user just typed.
  finishInlineEditing();
  // Offer the document's name, but never that of an existing picture: that
  // is usually the original that was opened.
  QString proposed;
  const QString document =
      currentFilePath_.isEmpty() ? suggestedSavePath_ : currentFilePath_;
  if (!document.isEmpty()) {
    const QFileInfo info(document);
    const QString stem = info.absoluteDir().filePath(info.completeBaseName());
    proposed = stem + QStringLiteral(".png");
    if (QFileInfo::exists(proposed))
      proposed = stem + QStringLiteral("-edited.png");
  }

  QString selectedFilter;
  QString fileName = FileDialogs::getSave(
      this, "Export", proposed,
#ifdef HAVE_QT_SVG
      "PNG (*.png);;JPEG (*.jpg);;BMP (*.bmp);;WebP (*.webp);;TIFF "
      "(*.tiff *.tif);;PDF (*.pdf);;SVG (*.svg);;"
      "Project (*.fspd)",
#else
      "PNG (*.png);;JPEG (*.jpg);;BMP (*.bmp);;WebP (*.webp);;TIFF "
      "(*.tiff *.tif);;PDF (*.pdf);;Project (*.fspd)",
#endif
      &selectedFilter);
  if (fileName.isEmpty())
    return;
  // No extension typed: take it from the chosen filter ("PNG (*.png)").
  if (DocumentExporter::formatForFileName(fileName) == ExportFormat::Unknown) {
    const int star = selectedFilter.indexOf(QLatin1String("*."));
    const QString ext = star >= 0 ? selectedFilter.mid(star + 1)
                                        .section(QLatin1Char(' '), 0, 0)
                                        .remove(QLatin1Char(')'))
                                  : QStringLiteral(".png");
    fileName = withSuffixConfirmed(this, fileName, fileName + ext);
    if (fileName.isEmpty())
      return;
  }

  // Choosing the project format here is a native Save As.
  if (fileName.endsWith(".fspd", Qt::CaseInsensitive)) {
    saveProjectTo(fileName);
    return;
  }

  // Everything else is an export: a copy in another format. It never marks
  // the document as saved, since it cannot be reopened with its layers and
  // editable objects.
  showBusySpinner(tr("Exporting…"));
  DocumentExporter exporter(layerManager_, backgroundImage_, backgroundColor_);
  exporter.setFallbackRect(scene_->sceneRect());
  if (pageFixed_)
    exporter.setPageRect(scene_->sceneRect());
  const ExportResult result = exporter.exportToFile(fileName);
  hideBusySpinner();
  reportExportResult(fileName, result);
  // Exports are deliberately not added to Recent Files: they are not
  // documents this app can reopen (PDF) or would silently turn into the
  // base image (PNG/JPG).
}

void Canvas::reportExportResult(const QString &fileName,
                                const ExportResult &result) {
  if (!result.ok) {
    emit saveFailed(result.error);
    QMessageBox::warning(this, tr("Export Failed"), result.error);
    return;
  }
  if (!result.warnings.isEmpty()) {
    QMessageBox box(QMessageBox::Information, tr("Export Notes"),
                    tr("Exported %1. Some content could not be kept exactly "
                       "as it is in the drawing:")
                        .arg(QDir::toNativeSeparators(fileName)),
                    QMessageBox::Ok, this);
    box.setInformativeText(result.warnings.join(QStringLiteral("\n\n")));
    box.exec();
  }
}

void Canvas::openFile() {
  resetColorSelection();
  QString fileFilter =
#ifdef HAVE_QT_SVG
      "All Supported (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.tiff *.tif *.svg "
      "*.fspd);;Images "
      "(*.png *.jpg *.jpeg *.bmp *.gif *.webp *.tiff *.tif *.svg);;Project "
      "Files "
      "(*.fspd);;All (*)";
#else
      "All Supported (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.tiff *.tif "
      "*.fspd);;Images (*.png "
      "*.jpg *.jpeg *.bmp *.gif *.webp *.tiff *.tif);;Project Files "
      "(*.fspd);;All (*)";
#endif
  QString fileName = FileDialogs::getOpen(this, "Open File", "", fileFilter);
  if (fileName.isEmpty())
    return;

  // Handle project files
  if (fileName.endsWith(".fspd", Qt::CaseInsensitive)) {
    loadProjectFile(fileName);
    return;
  }

#ifdef HAVE_QT_SVG
  if (fileName.endsWith(".svg", Qt::CaseInsensitive)) {
    // Drop it in the middle of the view (the default position is the scene
    // origin, which put most of the image off the canvas).
    if (importSvg(fileName, mapToScene(viewport()->rect().center())))
      RecentFilesManager::instance().addRecentFile(fileName);
    return;
  }
#endif
  openImageDocument(fileName);
}

void Canvas::openRecentFile(const QString &filePath) {
  resetColorSelection();
  if (filePath.isEmpty())
    return;
  // Check before any "save changes?" prompt: a missing file must not cost
  // the user their unsaved work, and its stale menu entry goes away.
  if (!QFileInfo::exists(filePath)) {
    RecentFilesManager::instance().removeRecentFile(filePath);
    QMessageBox::warning(this, tr("Open Failed"),
                         tr("The file no longer exists:\n%1")
                             .arg(QDir::toNativeSeparators(filePath)));
    return;
  }

  // Handle project files
  if (filePath.endsWith(".fspd", Qt::CaseInsensitive)) {
    loadProjectFile(filePath);
    return;
  }
#ifdef HAVE_QT_SVG
  if (filePath.endsWith(".svg", Qt::CaseInsensitive)) {
    if (importSvg(filePath, mapToScene(viewport()->rect().center())))
      RecentFilesManager::instance().addRecentFile(filePath);
    return;
  }
#endif

  openImageDocument(filePath);
}

void Canvas::saveProject() {
  finishInlineEditing(); // include text still being typed
  QString fileName = FileDialogs::getSave(
      this, "Save Project As",
      currentFilePath_.isEmpty() ? suggestedSavePath_ : currentFilePath_,
      ProjectSerializer::fileFilter());
  if (fileName.isEmpty())
    return;
  if (!fileName.endsWith(".fspd", Qt::CaseInsensitive))
    fileName = withSuffixConfirmed(this, fileName, fileName + ".fspd");
  if (fileName.isEmpty())
    return;
  saveProjectTo(fileName);
}

void Canvas::saveDocument() {
  finishInlineEditing(); // include text still being typed
  if (currentFilePath_.isEmpty()) {
    saveProject(); // never saved (or recovered): ask where
    return;
  }
  saveProjectTo(currentFilePath_);
}

bool Canvas::saveProjectTo(const QString &fileName, bool interactive) {
  if (!scene_ || !layerManager_)
    return false;
  finishInlineEditing(); // include text still being typed
  ProjectSerializer::SaveOptions options;
  options.backgroundImage = backgroundImage_;
  options.pageFixed = pageFixed_;

  // Preflight: everything must have an editable representation, or the
  // user decides whether flattening it into an image is acceptable.
  const QStringList unsupported =
      ProjectSerializer::findUnsupportedItems(itemStore(), layerManager_);
  if (!unsupported.isEmpty()) {
    if (!interactive) {
      emit saveFailed(tr("%1 object(s) have no editable project format.")
                          .arg(unsupported.size()));
      return false;
    }
    QMessageBox box(QMessageBox::Warning, tr("Flatten Objects?"),
                    tr("%1 object(s) cannot be saved in an editable form. "
                       "They can be saved as images instead (they will "
                       "look the same but can no longer be edited as "
                       "objects).")
                        .arg(unsupported.size()),
                    QMessageBox::NoButton, this);
    box.setDetailedText(unsupported.join(QLatin1Char('\n')));
    QPushButton *flatten =
        box.addButton(tr("Save as Images"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != flatten)
      return false; // document stays modified
    options.allowRasterFallback = true;
  }

  showBusySpinner(tr("Saving project…"));
  ProjectSerializer::SaveStatus status;
  const bool saved = ProjectSerializer::saveProject(
      fileName, scene_, itemStore(), layerManager_, documentRect(),
      backgroundColor_, options, &status);
  hideBusySpinner();
  if (!saved) {
    // The previous file (if any) is untouched and the document stays
    // modified, so the exit prompt keeps protecting the work.
    emit saveFailed(status.message);
    if (interactive)
      QMessageBox::warning(this, tr("Save Failed"),
                           status.message.isEmpty()
                               ? tr("Could not save project: %1")
                                     .arg(QDir::toNativeSeparators(fileName))
                               : status.message);
    return false;
  }
  currentFilePath_ = fileName;
  if (!unattended_)
    RecentFilesManager::instance().addRecentFile(fileName);
  emit documentSaved();
  return true;
}

void Canvas::openProject() {
  resetColorSelection();
  QString fileName = FileDialogs::getOpen(this, "Open Project", "",
                                          ProjectSerializer::fileFilter());
  if (fileName.isEmpty())
    return;
  loadProjectFile(fileName);
}

bool Canvas::loadProjectFile(const QString &fileName, bool addToRecentFiles,
                             bool recovered) {
  if (discardChangesHandler_ && !discardChangesHandler_())
    return false;
  QRectF loadedRect;
  QColor loadedBg;
  showBusySpinner(tr("Loading project…"));
  // Loading replaces the whole document: drop in-progress previews and
  // handles so no tool keeps pointing at items from the old one.
  abortInProgressDrawing();
  clearTransformHandles();
  clearArea();
  ProjectSerializer::LoadExtras extras;
  QString loadError;
  const bool loaded = ProjectSerializer::loadProject(
      fileName, scene_, itemStore(), layerManager_, loadedRect, loadedBg,
      &extras, &loadError);
  if (loaded) {
    backgroundColor_ = loadedBg;
    eraserPen_.setColor(backgroundColor_);
    scene_->setSceneRect(loadedRect);
    scene_->setBackgroundBrush(backgroundColor_);
    scene_->setProperty("documentBackground", backgroundColor_);
    ensurePenContrast();
    labelShapes_.clear();
    pageFixed_ = extras.pageFixed;
    // Older projects kept an opened picture outside every layer: it becomes
    // an ordinary locked object.
    if (extras.hasBackgroundImage) {
      adoptBaseImage(extras.backgroundImage, extras.backgroundImagePos,
                     extras.backgroundImageVisible);
    }
    viewport()->update();
    if (addToRecentFiles && !unattended_)
      RecentFilesManager::instance().addRecentFile(fileName);
    // The old document's history is meaningless now; drop it so undo can
    // never interleave actions across documents.
    if (undoRedoManager_)
      undoRedoManager_->clearOwnedBy(this);
    // A recovery snapshot is not the user's file: saving must ask where
    // rather than overwrite the snapshot (or the original document).
    currentFilePath_ = recovered ? QString() : fileName;
    suggestedSavePath_.clear(); // a recovery sets its own after loading
    if (recovered)
      emit documentRecovered();
    else
      emit documentLoaded();
    // Show all of it, as when a picture is opened.
    if (pageFixed_)
      showWholePage();
    else
      zoomToFit();
  }
  hideBusySpinner();
  if (loaded && !extras.warnings.isEmpty()) {
    extras.warnings.removeDuplicates();
    reportProblem(tr("Project Opened With Problems"),
                  extras.warnings.join(QLatin1Char('\n')));
  }
  if (!loaded) {
    reportProblem(tr("Open Failed"),
                  loadError.isEmpty()
                      ? tr("Could not open project: %1").arg(fileName)
                      : loadError);
  }
  return loaded;
}

void Canvas::exportToPDF() {
  QString fileName =
      FileDialogs::getSave(this, "Export to PDF", "", "PDF (*.pdf)");
  if (fileName.isEmpty())
    return;
  if (!fileName.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive))
    fileName = withSuffixConfirmed(this, fileName, fileName + ".pdf");
  if (fileName.isEmpty())
    return;
  exportToPDFWithFilename(fileName);
}

void Canvas::exportToPDFWithFilename(const QString &fileName) {
  finishInlineEditing(); // include text still being typed
  showBusySpinner(tr("Exporting PDF…"));
  DocumentExporter exporter(layerManager_, backgroundImage_, backgroundColor_);
  exporter.setFallbackRect(scene_->sceneRect());
  if (pageFixed_)
    exporter.setPageRect(scene_->sceneRect());
  const ExportResult result =
      exporter.exportToFile(fileName, ExportFormat::Pdf);
  hideBusySpinner();
  reportExportResult(fileName, result);
  // Exports are deliberately not added to Recent Files: they are not
  // documents this app can reopen (PDF) or would silently turn into the
  // base image (PNG/JPG).
}

void Canvas::createTextItem(const QPointF &pos, QGraphicsItem *shape) {
  // Create text item with inline editing
  auto *textItem = new LatexTextItem();
  textItem->setFont(QFont("Arial", newTextSize()));
  QColor color = currentPen_.color();
  if (auto *filled = dynamic_cast<QAbstractGraphicsShapeItem *>(shape)) {
    // On a filled shape the text has to stand out from the fill.
    const QBrush brush = filled->brush();
    const QColor ground = fillBaseColor(brush);
    if (brush.style() != Qt::NoBrush && ground.alpha() > 96)
      color = qGray(ground.rgb()) > 140 ? Qt::black : Qt::white;
  }
  textItem->setTextColor(color);
  textItem->setPos(pos);

  if (sceneController_) {
    sceneController_->addItem(textItem);
  } else {
    scene_->addItem(textItem);
  }
  // The first edit session is recorded as the draw action, not as an edit.
  textItem->setProperty("editUndoPaused", true);
  const ItemId textId =
      itemStore() ? itemStore()->idForItem(textItem) : ItemId();
  if (Attachments::asConnector(shape))
    textItem->setData(AppConstants::LineLabelDataKey, true);
  if (shape && textId.isValid()) {
    const ItemId shapeId = itemStore()->idForItem(shape);
    if (shapeId.isValid())
      labelShapes_.insert(textId, {shapeId, QPointF()});
  }

  // Connect to handle when editing is finished
  // Use QPointer to safely track the textItem in case it gets deleted before
  // signal fires
  // Runs once, for the initial edit session only: later edits of an item
  // already on the undo stack must not push it again (or delete it from
  // under the stack when cleared).
  auto textHandled = std::make_shared<bool>(false);
  auto onTextEditDone = [this, textItem = QPointer<LatexTextItem>(textItem),
                         textHandled, textId]() {
    if (*textHandled)
      return;
    *textHandled = true;
    // Check if textItem is still valid (not deleted)
    if (!textItem) {
      return;
    }
    // If the text is empty after editing, remove the item
    if (textItem->text().trimmed().isEmpty()) {
      labelShapes_.remove(textId);
      if (sceneController_) {
        sceneController_->removeItem(textItem, false);
      } else {
        scene_->removeItem(textItem);
        onItemRemoved(textItem);
        textItem->deleteLater();
      }
    } else {
      recentreLabel(textId);
      // Add to undo stack only when there's actual content
      addDrawAction(textItem);
      textItem->setProperty("editUndoText", textItem->text());
      textItem->setProperty("editUndoPaused", false);
    }
  };
  connect(textItem, &LatexTextItem::editingFinished, this, onTextEditDone);
  // Escape-cancelling a brand new item must discard it too.
  connect(textItem, &LatexTextItem::editingCancelled, this, onTextEditDone);

  // Start inline editing immediately
  textItem->startEditing();
  recentreLabel(textId); // the editor opens in the middle of the shape
}

void Canvas::createMermaidItem(const QPointF &pos) {
  // Create mermaid item with inline editing
  auto *mermaidItem = new MermaidTextItem();
  mermaidItem->setPos(pos);

  if (sceneController_) {
    sceneController_->addItem(mermaidItem);
  } else {
    scene_->addItem(mermaidItem);
  }
  mermaidItem->setProperty("editUndoPaused", true);

  // Connect to handle when editing is finished
  // Runs once, for the initial edit session only (see createTextItem).
  auto mermaidHandled = std::make_shared<bool>(false);
  auto onMermaidEditDone =
      [this, mermaidItem = QPointer<MermaidTextItem>(mermaidItem),
       mermaidHandled]() {
        if (*mermaidHandled)
          return;
        *mermaidHandled = true;
        // Check if mermaidItem is still valid (not deleted)
        if (!mermaidItem) {
          return;
        }
        // If the code is empty after editing, remove the item
        if (mermaidItem->mermaidCode().trimmed().isEmpty()) {
          if (sceneController_) {
            sceneController_->removeItem(mermaidItem, false);
          } else {
            scene_->removeItem(mermaidItem);
            onItemRemoved(mermaidItem);
            mermaidItem->deleteLater();
          }
        } else {
          // Add to undo stack only when there's actual content
          addDrawAction(mermaidItem);
          mermaidItem->setProperty("editUndoText", mermaidItem->mermaidCode());
          mermaidItem->setProperty("editUndoPaused", false);
        }
      };
  connect(mermaidItem, &MermaidTextItem::editingFinished, this,
          onMermaidEditDone);
  // Escape-cancelling a brand new item must discard it too.
  connect(mermaidItem, &MermaidTextItem::editingCancelled, this,
          onMermaidEditDone);

  // Start inline editing immediately
  mermaidItem->startEditing();
}

QGraphicsPixmapItem *Canvas::findPixmapItemAt(const QPointF &scenePoint) const {
  if (!scene_) {
    return nullptr;
  }

  const QList<QGraphicsItem *> itemsAtPoint = scene_->items(scenePoint);
  for (QGraphicsItem *item : itemsAtPoint) {
    if (!item || item == eraserPreview_ || item == colorSelectionOverlay_) {
      continue;
    }

    auto *pixmapItem = dynamic_cast<QGraphicsPixmapItem *>(item);
    if (!pixmapItem || pixmapItem->pixmap().isNull()) {
      continue;
    }

    const QPointF localPoint =
        pixmapItem->mapFromScene(scenePoint) - pixmapItem->offset();
    const QSizeF pixmapSize =
        pixmapItem->pixmap().size() / pixmapItem->pixmap().devicePixelRatio();
    if (QRectF(QPointF(0, 0), pixmapSize).contains(localPoint)) {
      return pixmapItem;
    }
  }

  return nullptr;
}

QImage Canvas::createColorSelectionMask(const QImage &image, const QPoint &seed,
                                        int tolerance, bool contiguous) const {
  QImage src = image.convertToFormat(QImage::Format_ARGB32);
  QImage mask(src.size(), QImage::Format_Grayscale8);
  mask.fill(0);

  if (src.isNull() || !src.rect().contains(seed)) {
    return mask;
  }

  const QRgb seedPixel = src.pixel(seed);
  if (qAlpha(seedPixel) == 0) {
    return mask;
  }

  const int boundedTolerance = qBound(0, tolerance, 255);
  const int toleranceSq = boundedTolerance * boundedTolerance * 4;

  auto matchesSeed = [&](int x, int y) -> bool {
    const QRgb pixel = src.pixel(x, y);
    return qAlpha(pixel) > 0 &&
           colorDistanceSquared(pixel, seedPixel) <= toleranceSq;
  };

  if (contiguous) {
    // Pixels are marked when they are queued (not when dequeued), so each
    // is queued at most once; the old scheme queued every pixel up to four
    // times, which on a large flat image exhausted memory.
    std::vector<QPoint> stack;
    mask.scanLine(seed.y())[seed.x()] = COLOR_SELECTION_MARK;
    stack.push_back(seed);
    const QPoint kNeighbours[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    while (!stack.empty()) {
      const QPoint p = stack.back();
      stack.pop_back();
      for (const QPoint &d : kNeighbours) {
        const QPoint n = p + d;
        if (n.x() < 0 || n.y() < 0 || n.x() >= src.width() ||
            n.y() >= src.height())
          continue;
        uchar *maskRow = mask.scanLine(n.y());
        if (maskRow[n.x()] == COLOR_SELECTION_MARK ||
            !matchesSeed(n.x(), n.y()))
          continue;
        maskRow[n.x()] = COLOR_SELECTION_MARK;
        stack.push_back(n);
      }
    }
  } else {
    for (int y = 0; y < src.height(); ++y) {
      uchar *maskRow = mask.scanLine(y);
      for (int x = 0; x < src.width(); ++x) {
        if (matchesSeed(x, y)) {
          maskRow[x] = COLOR_SELECTION_MARK;
        }
      }
    }
  }

  return mask;
}

void Canvas::refreshColorSelectionOverlay() {
  if (!scene_) {
    return;
  }

  QGraphicsPixmapItem *sourceItem = colorSelectionSource();
  if (!sourceItem || colorSelectionMask_.isNull() ||
      !colorSelectionHasPixels_) {
    resetColorSelection();
    return;
  }

  QImage sourceImage =
      sourceItem->pixmap().toImage().convertToFormat(QImage::Format_ARGB32);
  if (sourceImage.isNull() ||
      sourceImage.size() != colorSelectionMask_.size()) {
    resetColorSelection();
    return;
  }

  QImage overlayImage(colorSelectionMask_.size(),
                      QImage::Format_ARGB32_Premultiplied);
  overlayImage.fill(Qt::transparent);

  for (int y = 0; y < colorSelectionMask_.height(); ++y) {
    const uchar *maskRow = colorSelectionMask_.constScanLine(y);
    QRgb *overlayRow = reinterpret_cast<QRgb *>(overlayImage.scanLine(y));
    for (int x = 0; x < colorSelectionMask_.width(); ++x) {
      if (maskRow[x] == COLOR_SELECTION_MARK) {
        overlayRow[x] = qPremultiply(qRgba(70, 170, 255, 96));
      }
    }
  }

  if (!colorSelectionOverlay_) {
    colorSelectionOverlay_ =
        new QGraphicsPixmapItem(QPixmap::fromImage(overlayImage));
    colorSelectionOverlay_->setAcceptedMouseButtons(Qt::NoButton);
    colorSelectionOverlay_->setFlag(QGraphicsItem::ItemIsSelectable, false);
    colorSelectionOverlay_->setFlag(QGraphicsItem::ItemIsMovable, false);
    scene_->addItem(colorSelectionOverlay_);
  } else {
    colorSelectionOverlay_->setPixmap(QPixmap::fromImage(overlayImage));
  }

  // Full scene mapping: pos()/transform() are parent-relative, so an image
  // inside a moved group would get a misplaced overlay.
  colorSelectionOverlay_->setPos(0, 0);
  colorSelectionOverlay_->setTransform(sourceItem->sceneTransform());
  colorSelectionOverlay_->setOffset(sourceItem->offset());
  colorSelectionOverlay_->setOpacity(1.0);
  colorSelectionOverlay_->setZValue(1e8 - 2); // above layer content
  colorSelectionOverlay_->setVisible(currentShape_ == ColorSelect);
}

void Canvas::resetColorSelection() {
  colorSelectionOnBase_ = false;
  colorSelectionItemId_ = ItemId();
  colorSelectionMask_ = QImage();
  colorSelectionHasPixels_ = false;

  if (colorSelectionOverlay_) {
    if (scene_) {
      scene_->removeItem(colorSelectionOverlay_);
    }
    delete colorSelectionOverlay_;
    colorSelectionOverlay_ = nullptr;
  }
}

bool Canvas::selectByColorAt(const QPointF &scenePoint,
                             Qt::KeyboardModifiers modifiers) {
  if (!scene_) {
    return false;
  }

  QGraphicsPixmapItem *pixmapItem = findPixmapItemAt(scenePoint);
  if (!pixmapItem || isLayerLocked(pixmapItem)) {
    emit statusMessage(
        pixmapItem ? tr("That image is locked.")
                   : tr("Color Select works on images: click inside one."));
    resetColorSelection();
    return false;
  }

  QImage image =
      pixmapItem->pixmap().toImage().convertToFormat(QImage::Format_ARGB32);
  if (image.isNull()) {
    resetColorSelection();
    return false;
  }

  // Item coordinates -> pixel index: account for the item's offset and for
  // HiDPI pixmaps (a logical coordinate is dpr pixels wide).
  const QPointF localPoint =
      (pixmapItem->mapFromScene(scenePoint) - pixmapItem->offset()) *
      pixmapItem->pixmap().devicePixelRatio();
  const QPoint seed(static_cast<int>(std::floor(localPoint.x())),
                    static_cast<int>(std::floor(localPoint.y())));
  if (!image.rect().contains(seed)) {
    resetColorSelection();
    return false;
  }

  bool contiguous = colorSelectContiguous_;
  if (modifiers & Qt::ShiftModifier) {
    contiguous = !contiguous;
  }

  QImage mask =
      createColorSelectionMask(image, seed, colorSelectTolerance_, contiguous);

  bool hasPixels = false;
  for (int y = 0; y < mask.height() && !hasPixels; ++y) {
    const uchar *row = mask.constScanLine(y);
    for (int x = 0; x < mask.width(); ++x) {
      if (row[x] == COLOR_SELECTION_MARK) {
        hasPixels = true;
        break;
      }
    }
  }

  if (!hasPixels) {
    resetColorSelection();
    return false;
  }

  ItemStore *store = itemStore();
  if (!store) {
    resetColorSelection();
    return false;
  }

  // The base photo must stay out of the item store: the canvas deletes it
  // itself, and the store would delete it a second time.
  const bool onBase = pixmapItem == backgroundImage_;
  ItemId itemId;
  if (!onBase) {
    itemId = store->idForItem(pixmapItem);
    if (!itemId.isValid())
      itemId = store->registerItem(pixmapItem);
    if (!itemId.isValid()) {
      resetColorSelection();
      return false;
    }
  }

  colorSelectionOnBase_ = onBase;
  colorSelectionItemId_ = itemId;
  colorSelectionMask_ = std::move(mask);
  colorSelectionHasPixels_ = true;
  refreshColorSelectionOverlay();
  return true;
}

void Canvas::extractColorSelectionToNewLayer() {
  if (!hasActiveColorSelection()) {
    QMessageBox::information(
        this, "No Color Selection",
        "Use the Color Select tool on an image before extracting.");
    return;
  }

  ItemStore *store = itemStore();
  if (!store) {
    return;
  }

  QGraphicsPixmapItem *sourceItem = colorSelectionSource();
  if (!sourceItem) {
    resetColorSelection();
    return;
  }

  QImage originalImage =
      sourceItem->pixmap().toImage().convertToFormat(QImage::Format_ARGB32);
  if (originalImage.isNull() ||
      originalImage.size() != colorSelectionMask_.size()) {
    resetColorSelection();
    return;
  }

  QImage extractedImage(originalImage.size(), QImage::Format_ARGB32);
  extractedImage.fill(Qt::transparent);
  QImage remainingImage = originalImage;

  bool anyExtracted = false;
  for (int y = 0; y < originalImage.height(); ++y) {
    const uchar *maskRow = colorSelectionMask_.constScanLine(y);
    const QRgb *sourceRow =
        reinterpret_cast<const QRgb *>(originalImage.constScanLine(y));
    QRgb *extractedRow = reinterpret_cast<QRgb *>(extractedImage.scanLine(y));
    QRgb *remainingRow = reinterpret_cast<QRgb *>(remainingImage.scanLine(y));

    for (int x = 0; x < originalImage.width(); ++x) {
      if (maskRow[x] == COLOR_SELECTION_MARK) {
        extractedRow[x] = sourceRow[x];
        remainingRow[x] = qRgba(qRed(sourceRow[x]), qGreen(sourceRow[x]),
                                qBlue(sourceRow[x]), 0);
        anyExtracted = true;
      }
    }
  }

  if (!anyExtracted) {
    QMessageBox::information(this, "Empty Selection",
                             "No pixels were selected for extraction.");
    return;
  }

  // Only as large as what was picked, so that its handles fit it.
  QRect picked;
  for (int y = 0; y < colorSelectionMask_.height(); ++y) {
    const uchar *row = colorSelectionMask_.constScanLine(y);
    for (int x = 0; x < colorSelectionMask_.width(); ++x)
      if (row[x] == COLOR_SELECTION_MARK)
        picked |= QRect(x, y, 1, 1);
  }
  auto *newItem =
      new QGraphicsPixmapItem(QPixmap::fromImage(extractedImage.copy(picked)));
  // Scene mapping of the source (correct even inside a moved group); the z
  // value comes from the new layer below.
  newItem->setTransform(sourceItem->sceneTransform());
  newItem->setOffset(sourceItem->offset() +
                     QPointF(picked.topLeft()) /
                         sourceItem->pixmap().devicePixelRatio());
  newItem->setData(AppConstants::ItemOpacityDataKey,
                   sourceItem->data(AppConstants::ItemOpacityDataKey));
  newItem->setOpacity(sourceItem->opacity());
  newItem->setFlag(QGraphicsItem::ItemIsSelectable, true);
  newItem->setFlag(QGraphicsItem::ItemIsMovable, true);

  Layer *newLayer = nullptr;
  // Shared with the undo callbacks: redo recreates the layer under a new id.
  auto newLayerId = std::make_shared<QUuid>();
  // It goes right above the picture it came from, not over the drawing.
  Layer *sourceLayer =
      layerManager_
          ? layerManager_->findLayerForItem(sourceItem->topLevelItem())
          : nullptr;
  int above = -1;
  for (int i = 0; layerManager_ && i < layerManager_->layerCount(); ++i)
    if (layerManager_->layer(i) == sourceLayer)
      above = i + 1;
  const auto place = [this, above]() {
    if (layerManager_ && above >= 0 && above < layerManager_->layerCount() - 1)
      layerManager_->moveLayer(layerManager_->layerCount() - 1, above);
  };
  const QString layerName =
      QString("Color Selection %1")
          .arg(layerManager_ ? layerManager_->layerCount() + 1 : 1);
  if (layerManager_) {
    newLayer = layerManager_->createLayer(layerName, Layer::Type::Raster);
    if (newLayer) {
      *newLayerId = newLayer->id();
      place();
      newLayer = layerManager_->layer(*newLayerId);
      layerManager_->setActiveLayer(*newLayerId);
    }
  }

  ItemId newItemId;
  if (sceneController_) {
    newItemId = sceneController_->addItem(newItem, newLayer);
  } else {
    scene_->addItem(newItem);
    newItemId = registerItem(newItem);
    if (newLayer) {
      newLayer->addItem(newItem);
    }
  }

  if (!newItemId.isValid()) {
    if (scene_) {
      scene_->removeItem(newItem);
    }
    delete newItem;
    return;
  }

  const QPixmap before = sourceItem->pixmap();
  const QPixmap after = QPixmap::fromImage(remainingImage);
  sourceItem->setPixmap(after);
  if (layerManager_)
    layerManager_->updateLayerZOrder(); // new layer's item goes on top

  auto onAdd = [this, newLayerId](QGraphicsItem *added) {
    if (!layerManager_ || !added) {
      return;
    }
    if (!newLayerId->isNull()) {
      if (Layer *layer = layerManager_->layer(*newLayerId)) {
        layer->addItem(added);
        layerManager_->updateLayerZOrder();
        return;
      }
    }
    layerManager_->addItemToActiveLayer(added);
  };
  auto onRemove = [this](QGraphicsItem *removed) { onItemRemoved(removed); };

  auto action = std::make_unique<CompositeAction>();
  // First in the composite: its undo runs last (after the extracted item was
  // removed) and drops the then-empty layer; its redo runs first and
  // recreates the layer the item goes back into.
  action->addAction(std::make_unique<CallbackAction>(
      "Extract Color Selection Layer",
      [this, newLayerId]() {
        if (!layerManager_ || newLayerId->isNull())
          return;
        Layer *layer = layerManager_->layer(*newLayerId);
        if (layer && layer->itemCount() == 0 && layerManager_->layerCount() > 1)
          layerManager_->deleteLayer(*newLayerId);
      },
      [this, newLayerId, layerName, place]() {
        if (!layerManager_ || layerManager_->layer(*newLayerId))
          return;
        if (Layer *layer =
                layerManager_->createLayer(layerName, Layer::Type::Raster)) {
          *newLayerId = layer->id();
          place();
        }
      }));
  if (colorSelectionOnBase_) {
    // Matched by pixel data: the base photo can be replaced without undo.
    const auto swap = [this](const QPixmap &from, const QPixmap &to) {
      if (backgroundImage_ &&
          backgroundImage_->pixmap().cacheKey() == from.cacheKey())
        backgroundImage_->setPixmap(to);
    };
    action->addAction(std::make_unique<CallbackAction>(
        "Cut Out", [swap, before, after]() { swap(after, before); },
        [swap, before, after]() { swap(before, after); }));
  } else {
    action->addAction(std::make_unique<RasterPixmapAction>(
        colorSelectionItemId_, store, originalImage, remainingImage));
  }
  action->addAction(
      std::make_unique<DrawAction>(newItemId, store, onAdd, onRemove));
  addAction(std::move(action));

  scene_->clearSelection();
  newItem->setSelected(true);
  resetColorSelection();
  emit canvasModified();
}

void Canvas::clearColorSelection() { resetColorSelection(); }

void Canvas::setColorSelectTolerance() {
  bool ok = false;
  int value = QInputDialog::getInt(this, "Color Select Tolerance",
                                   "Tolerance (0-255):", colorSelectTolerance_,
                                   0, 255, 1, &ok);
  if (!ok) {
    return;
  }
  colorSelectTolerance_ = value;
}

void Canvas::toggleColorSelectContiguous() {
  colorSelectContiguous_ = !colorSelectContiguous_;
}

void Canvas::fillAt(const QPointF &point) {
  if (!scene_ || bucketFill(point))
    return;

  const bool filled = fillTopItemAtPoint(
      scene_, point, fillBrush_, itemStore(), backgroundImage_, eraserPreview_,
      [this](std::unique_ptr<Action> action) {
        if (action) {
          addAction(std::move(action));
        }
      },
      [this](QGraphicsItem *item) { return isItemLocked(item); });
  if (filled)
    return;
  const QList<QGraphicsItem *> hit = scene_->items(point);
  if (std::none_of(hit.cbegin(), hit.cend(), [this](QGraphicsItem *item) {
        return item != backgroundImage_ && item != eraserPreview_;
      }))
    emit statusMessage(
        tr("Fill recolors an object: click a shape, stroke or text."));
}

void Canvas::drawArrow(const QPointF &start, const QPointF &end, bool attach) {
  if (!scene_)
    return;
  // Drawn from one box into another, an arrow runs edge to edge.
  const QLineF line =
      attach ? Attachments::snapToShapes(QLineF(start, end), documentItems(),
                                         attachTolerance())
             : QLineF(start, end);
  auto li = new QGraphicsLineItem(line);
  li->setPen(shapePen()); // the head below stays solid
  const QPointF tail = line.p1(), tip = line.p2();
  double angle = std::atan2(tip.y() - tail.y(), tip.x() - tail.x());
  double sz = currentPen_.width() * 4;
  QPolygonF ah;
  ah << tip
     << tip - QPointF(std::cos(angle - M_PI / 6) * sz,
                      std::sin(angle - M_PI / 6) * sz)
     << tip - QPointF(std::cos(angle + M_PI / 6) * sz,
                      std::sin(angle + M_PI / 6) * sz);
  auto ahi = new QGraphicsPolygonItem(ah);
  ahi->setPen(currentPen_);
  ahi->setBrush(currentPen_.color());

  auto *group = new Attachments::ArrowGroup();
  group->addToGroup(li);
  group->addToGroup(ahi);
  group->setFlags(QGraphicsItem::ItemIsSelectable |
                  QGraphicsItem::ItemIsMovable);
  scene_->addItem(group);
  addDrawAction(group);
}

void Canvas::drawCurvedArrow(const QPointF &start, const QPointF &end,
                             Qt::KeyboardModifiers modifiers) {
  if (!scene_)
    return;
  const qreal arrowSize = qMax<qreal>(8.0, currentPen_.widthF() * 4.0);
  QPainterPath path = curvedArrowPath(start, end, modifiers, arrowSize);

  auto *pathItem = new QGraphicsPathItem(path);
  pathItem->setPen(shapePen());
  pathItem->setData(AppConstants::CurveDataKey, true);
  pathItem->setBrush(Qt::NoBrush);
  pathItem->setFlags(QGraphicsItem::ItemIsSelectable |
                     QGraphicsItem::ItemIsMovable);
  scene_->addItem(pathItem);

  addDrawAction(pathItem);
}

bool Canvas::isSelectableCanvasItem(const QGraphicsItem *item) const {
  if (!item)
    return false;
  if (item == eraserPreview_ || item == backgroundImage_ ||
      item == colorSelectionOverlay_)
    return false;
  if (item->type() == TransformHandleItem::Type)
    return false;
  if (!item->isVisible())
    return false;
  return item->flags() & QGraphicsItem::ItemIsSelectable;
}

bool Canvas::missesArrow(const QGraphicsItem *item, const QPoint &viewPos,
                         int radiusPx) const {
  // A selected arrow can still be dragged by its box.
  if (item->isSelected() || !isArrow(item))
    return false;
  QPainterPath area;
  area.addPolygon(mapToScene(QRect(viewPos - QPoint(radiusPx, radiusPx),
                                   viewPos + QPoint(radiusPx, radiusPx))));
  return !touchesParts(item, area);
}

QGraphicsItem *
Canvas::selectableCanvasItemAtViewportPos(const QPoint &viewPos,
                                          bool *overridden) const {
  const QList<QGraphicsItem *> hitItems = items(viewPos);
  const QPointF scenePos = mapToScene(viewPos);
  // Slack around a thin outline, in scene units.
  const qreal slack =
      SELECTION_FALLBACK_RADIUS_PX / 2.0 / qMax<qreal>(0.01, transform().m11());
  QGraphicsItem *bestFallback = nullptr;
  QGraphicsItem *frame = nullptr;
  for (QGraphicsItem *item : hitItems) {
    if (!isSelectableCanvasItem(item))
      continue;
    if (missesArrow(item, viewPos, 2)) {
      if (overridden)
        *overridden = true;
      continue;
    }
    if (item->flags() & QGraphicsItem::ItemIsMovable) {
      if (!frame) {
        if (!isUnfilledShape(item) ||
            drawnShape(item, slack).contains(item->mapFromScene(scenePos)))
          return item;
        frame = item;
      } else if (frame->sceneBoundingRect().contains(
                     item->sceneBoundingRect())) {
        // Inside the frame; a photo the frame only marks up is not.
        if (overridden)
          *overridden = true;
        return item;
      }
      continue;
    }
    if (!bestFallback)
      bestFallback = item;
  }
  return frame ? frame : bestFallback;
}

void Canvas::deselectMissedArrows(const QRect &band) {
  QPainterPath area;
  area.addPolygon(mapToScene(band));
  const QList<QGraphicsItem *> selected = scene_->selectedItems();
  for (QGraphicsItem *item : selected) {
    if (isArrow(item) && !touchesParts(item, area))
      item->setSelected(false);
  }
}

bool Canvas::isOpenFrameAt(const QGraphicsItem *item,
                           const QPoint &viewPos) const {
  if (!item || !Attachments::isShape(item) || !isUnfilledShape(item))
    return false;
  const qreal slack =
      SELECTION_FALLBACK_RADIUS_PX / 2.0 / qMax<qreal>(0.01, transform().m11());
  if (drawnShape(item, slack).contains(item->mapFromScene(mapToScene(viewPos))))
    return false; // on its outline: that takes hold of the box itself
  const QRectF bounds = item->sceneBoundingRect();
  const QList<QGraphicsItem *> all = documentItems();
  return std::any_of(all.cbegin(), all.cend(), [&](QGraphicsItem *other) {
    return other != item && isSelectableCanvasItem(other) &&
           !Attachments::isLabel(other) &&
           bounds.contains(other->sceneBoundingRect());
  });
}

QGraphicsItem *
Canvas::selectableCanvasItemNearViewportPos(const QPoint &viewPos,
                                            int radiusPx) const {
  const QRect searchRect(viewPos.x() - radiusPx, viewPos.y() - radiusPx,
                         radiusPx * 2 + 1, radiusPx * 2 + 1);
  const QList<QGraphicsItem *> hitItems =
      items(searchRect, Qt::IntersectsItemShape);
  QGraphicsItem *bestFallback = nullptr;
  for (QGraphicsItem *item : hitItems) {
    if (!isSelectableCanvasItem(item) || missesArrow(item, viewPos, radiusPx))
      continue;
    if (item->flags() & QGraphicsItem::ItemIsMovable)
      return item;
    if (!bestFallback)
      bestFallback = item;
  }
  return bestFallback;
}

QGraphicsItem *Canvas::movableCanvasItemNearViewportPos(const QPoint &viewPos,
                                                        int radiusPx) const {
  const QRect searchRect(viewPos.x() - radiusPx, viewPos.y() - radiusPx,
                         radiusPx * 2 + 1, radiusPx * 2 + 1);
  const QList<QGraphicsItem *> hitItems =
      items(searchRect, Qt::IntersectsItemShape);
  for (QGraphicsItem *item : hitItems) {
    if (!isSelectableCanvasItem(item) || missesArrow(item, viewPos, radiusPx))
      continue;
    if (item->flags() & QGraphicsItem::ItemIsMovable)
      return item;
  }
  return nullptr;
}

void Canvas::mousePressEvent(QMouseEvent *event) {
  if (!event)
    return;
  if (!scene_) {
    QGraphicsView::mousePressEvent(event);
    return;
  }

  if (viewPanButton_ != Qt::NoButton)
    return; // nothing else starts while the view is being dragged
  if (event->button() == Qt::MiddleButton ||
      (event->button() == Qt::LeftButton && spaceHeld_)) {
    if (!hasDragInProgress()) {
      viewPanButton_ = event->button();
      lastPanPoint_ = event->pos();
      viewport()->setCursor(Qt::ClosedHandCursor);
    }
    event->accept();
    return;
  }

  // Only handle left-click for tool actions; right-click is for context menu
  if (event->button() != Qt::LeftButton) {
    QGraphicsView::mousePressEvent(event);
    return;
  }

  // A second press means the release of the last drag never arrived.
  finishHeldGesture();
  leftButtonDown_ = true;
  ignoreUntilRelease_ = false;
  lastDragPos_ = event->pos();
  lastDragModifiers_ = event->modifiers();
  nearDrag_ = false;

  QPointF sp = mapToScene(event->pos());
  // Apply snapping for shape tools
  if ((snapToGrid_ || snapToObject_) &&
      (currentShape_ == Rectangle || currentShape_ == Diamond ||
       currentShape_ == Circle || currentShape_ == Line ||
       currentShape_ == Arrow || currentShape_ == CurvedArrow ||
       currentShape_ == Bezier || currentShape_ == TextOnPath)) {
    sp = snapPoint(sp);
  }
  emit cursorPositionChanged(sp);

  if (isAreaTool()) {
    areaPress(sp);
    return;
  }

  // Multi-click path tools own the whole gesture.
  if (activePathTool_) {
    if (!activePathTool_->hasActiveGesture() && !activeLayerAcceptsNewItems())
      return;
    activePathTool_->mousePressEvent(event, sp);
    event->accept();
    return;
  }

  if (currentShape_ == Selection) {
    trackingSelectionMove_ = false;
    selectionMoveStartPositions_.clear();
    // An end of the selected arrow wins over the shape it rests on.
    if (beginEndDrag(event->pos()))
      return;
    const QList<QGraphicsItem *> exactHitItems = items(event->pos());
    bool overridden = false;
    QGraphicsItem *interactionItem =
        selectableCanvasItemAtViewportPos(event->pos(), &overridden);
    bandPressPos_ = event->pos();
    // Between the objects of a multiple selection, but inside its box: that
    // takes hold of the selection.
    if (!interactionItem && event->modifiers() == Qt::NoModifier) {
      if (TransformHandleItem *box = selectionBox();
          box && box->targetRect().contains(sp)) {
        const QList<QGraphicsItem *> chosen = scene_->selectedItems();
        for (QGraphicsItem *item : chosen)
          if (item->flags() & QGraphicsItem::ItemIsMovable) {
            interactionItem = item;
            overridden = true;
            break;
          }
      }
    }
    const bool nearMiss = !interactionItem;
    // A shape's label is part of it: dragging the words drags the shape.
    if (interactionItem && !interactionItem->isSelected() &&
        Attachments::isLabel(interactionItem)) {
      QGraphicsItem *shape = shapeLabelledBy(interactionItem);
      if (shape && !isItemLocked(shape) && isSelectableCanvasItem(shape)) {
        interactionItem = shape;
        overridden = true;
      }
    }
    if (!interactionItem) {
      interactionItem = selectableCanvasItemNearViewportPos(
          event->pos(), SELECTION_FALLBACK_RADIUS_PX);
    }
    const bool clickedTransformHandle =
        !exactHitItems.isEmpty() &&
        exactHitItems.first()->type() == TransformHandleItem::Type;
    setDragMode((clickedTransformHandle || interactionItem)
                    ? QGraphicsView::NoDrag
                    : QGraphicsView::RubberBandDrag);

    // Dragging across the empty inside of a frame selects what is in it; a
    // click there still selects the frame.
    framePress_ = ItemId();
    if (!clickedTransformHandle && !overridden && !nearMiss &&
        event->modifiers() == Qt::NoModifier &&
        !interactionItem->isSelected() && itemStore() &&
        isOpenFrameAt(interactionItem, event->pos())) {
      finishInlineEditing();
      framePress_ = itemStore()->idForItem(interactionItem);
      if (framePress_.isValid()) {
        setDragMode(QGraphicsView::RubberBandDrag);
        interactionItem->setAcceptedMouseButtons(Qt::NoButton);
        QGraphicsView::mousePressEvent(event);
        interactionItem->setAcceptedMouseButtons(Qt::AllButtons);
        return;
      }
    }

    // Shift adds to / removes from the selection. Qt only knows Ctrl for
    // this, so toggle items here and pass Shift+rubber-band on as Ctrl.
    const bool shiftSelect = event->modifiers() & Qt::ShiftModifier;
    if (shiftSelect && !clickedTransformHandle && interactionItem) {
      interactionItem->setSelected(!interactionItem->isSelected());
      ignoreUntilRelease_ = true;
      return;
    }
    if ((nearMiss || overridden) && interactionItem &&
        !clickedTransformHandle) {
      // Thin lines and strokes are hard to hit exactly: a press just beside
      // one grabs it. Qt finds no item there (it would deselect everything
      // and move nothing), so select and drag it here. Likewise where Qt
      // would take an empty frame or an arrow's bounding box instead.
      finishInlineEditing();
      if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
        interactionItem->setSelected(!interactionItem->isSelected());
        if (!interactionItem->isSelected()) {
          ignoreUntilRelease_ = true;
          return;
        }
      } else if (!interactionItem->isSelected()) {
        scene_->clearSelection();
        interactionItem->setSelected(true);
      }
      nearDrag_ = true;
      nearDragMoved_ = false;
      nearDragPressPos_ = event->pos();
      nearDragOrigin_ = sp;
    } else {
      // Keep Qt from grabbing an arrow by its empty bounding box.
      QList<QGraphicsItem *> ignored;
      if (overridden && !clickedTransformHandle) {
        for (QGraphicsItem *item : exactHitItems) {
          if (missesArrow(item, event->pos(), 2) &&
              item->acceptedMouseButtons()) {
            ignored.append(item);
            ignored.append(item->childItems());
          }
        }
      }
      for (QGraphicsItem *item : ignored)
        item->setAcceptedMouseButtons(Qt::NoButton);
      if (shiftSelect && !clickedTransformHandle) {
        QMouseEvent extend(event->type(), event->position(),
                           event->globalPosition(), event->button(),
                           event->buttons(),
                           event->modifiers() | Qt::ControlModifier);
        QGraphicsView::mousePressEvent(&extend);
      } else {
        QGraphicsView::mousePressEvent(event);
      }
      for (QGraphicsItem *item : ignored)
        item->setAcceptedMouseButtons(Qt::AllButtons);

      if (clickedTransformHandle) {
        return;
      }
    }

    auto selectedItemsAfterPress = scene_->selectedItems();
    const bool hasMovableSelection = std::any_of(
        selectedItemsAfterPress.cbegin(), selectedItemsAfterPress.cend(),
        [](QGraphicsItem *item) {
          return item && (item->flags() & QGraphicsItem::ItemIsMovable);
        });
    if (!hasMovableSelection) {
      if (QGraphicsItem *movableFallback = movableCanvasItemNearViewportPos(
              event->pos(), SELECTION_FALLBACK_RADIUS_PX)) {
        const Qt::KeyboardModifiers modifiers = event->modifiers();
        const bool preserveSelection =
            modifiers.testFlag(Qt::ShiftModifier) ||
            modifiers.testFlag(Qt::ControlModifier) ||
            modifiers.testFlag(Qt::MetaModifier);
        if (!preserveSelection) {
          scene_->clearSelection();
        }
        movableFallback->setSelected(true);
      }
    }

    ItemStore *store = itemStore();
    if (!store) {
      return;
    }

    // A wire selects its two elements on the next event loop pass, which is
    // too late to record where they started: do it now.
    const QList<QGraphicsItem *> pressed = scene_->selectedItems();
    for (QGraphicsItem *item : pressed) {
      if (auto *wire = dynamic_cast<WireItem *>(item)) {
        for (ElectronicsElementItem *end :
             {wire->sourceElement(), wire->destElement()}) {
          if (end && (end->flags() & QGraphicsItem::ItemIsSelectable))
            end->setSelected(true);
        }
      }
    }

    const QList<QGraphicsItem *> selectedItems = scene_->selectedItems();
    for (QGraphicsItem *item : selectedItems) {
      if (!item)
        continue;
      if (item == eraserPreview_ || item == backgroundImage_ ||
          item == colorSelectionOverlay_)
        continue;
      if (item->type() == TransformHandleItem::Type || item->parentItem())
        continue;
      if (!(item->flags() & QGraphicsItem::ItemIsMovable))
        continue;

      ItemId id = store->idForItem(item);
      if (!id.isValid()) {
        id = registerItem(item);
      }
      if (!id.isValid())
        continue;

      selectionMoveStartPositions_.insert(id, item->pos());
    }

    trackingSelectionMove_ = !selectionMoveStartPositions_.isEmpty();
    if (trackingSelectionMove_) {
      QList<QGraphicsItem *> moving;
      for (auto it = selectionMoveStartPositions_.cbegin();
           it != selectionMoveStartPositions_.cend(); ++it)
        moving.append(store->item(it.key()));
      beginAttachments(moving);
    }
    if (trackingSelectionMove_ && (event->modifiers() & Qt::AltModifier))
      viewport()->setCursor(Qt::DragCopyCursor);
    return;
  }
  if (currentShape_ == LassoSelection) {
    // Shift or Ctrl adds to the selection, as with the rubber band.
    if (!(event->modifiers() &
          (Qt::ShiftModifier | Qt::ControlModifier | Qt::MetaModifier)))
      scene_->clearSelection();
    lassoPoints_.clear();
    lassoPoints_.append(sp);
    lassoDrawing_ = true;

    // Remove any leftover overlay from an aborted gesture instead of leaking
    // it and overwriting the pointer.
    if (lassoPathItem_) {
      scene_->removeItem(lassoPathItem_);
      delete lassoPathItem_;
      lassoPathItem_ = nullptr;
    }
    lassoPathItem_ = new QGraphicsPathItem();
    QPen dashPen(Qt::DashLine);
    dashPen.setColor(QColor(LassoSelectionTool::kLassoColorR,
                            LassoSelectionTool::kLassoColorG,
                            LassoSelectionTool::kLassoColorB));
    dashPen.setWidth(1);
    dashPen.setCosmetic(true);
    lassoPathItem_->setPen(dashPen);
    lassoPathItem_->setBrush(QBrush(QColor(
        LassoSelectionTool::kLassoColorR, LassoSelectionTool::kLassoColorG,
        LassoSelectionTool::kLassoColorB,
        LassoSelectionTool::kLassoFillAlpha)));
    lassoPathItem_->setZValue(1e9);
    lassoPathItem_->setFlag(QGraphicsItem::ItemIsSelectable, false);
    lassoPathItem_->setFlag(QGraphicsItem::ItemIsMovable, false);

    QPainterPath path;
    path.moveTo(sp);
    lassoPathItem_->setPath(path);
    scene_->addItem(lassoPathItem_);
    return;
  }
  if (currentShape_ == Pan) {
    isPanning_ = true;
    lastPanPoint_ = event->pos();
    setCursor(Qt::ClosedHandCursor);
    return;
  }
  if (currentShape_ == Text || currentShape_ == Mermaid) {
    // The inline editor is a proxy-widget child, so walk up to its owner.
    QGraphicsItem *hit = itemAt(event->pos());
    while (hit && !dynamic_cast<LatexTextItem *>(hit) &&
           !dynamic_cast<MermaidTextItem *>(hit))
      hit = hit->parentItem();
    if (hit && isItemLocked(hit))
      hit = nullptr; // locked text isn't editable; start a new item instead
    // A new editor takes focus with OtherFocusReason, which the old editor's
    // focus-out handler ignores, so commit open editors explicitly.
    finishInlineEditing(hit);
    auto *hitText = dynamic_cast<LatexTextItem *>(hit);
    auto *hitMermaid = dynamic_cast<MermaidTextItem *>(hit);
    if ((hitText && hitText->isEditing()) ||
        (hitMermaid && hitMermaid->isEditing())) {
      // Clicking inside the open editor places the caret.
      QGraphicsView::mousePressEvent(event);
      return;
    }
    if (hitText && currentShape_ == Text) {
      rememberLabel(hitText);
      hitText->startEditing();
      return;
    }
    if (hitMermaid && currentShape_ == Mermaid) {
      hitMermaid->startEditing();
      return;
    }
  }
  // A release lost to e.g. Alt-Tab can leave the previous gesture's
  // preview behind; it is not in any layer or the history, so drop it.
  for (QGraphicsItem **stale :
       {&tempShapeItem_, reinterpret_cast<QGraphicsItem **>(&currentPath_)}) {
    if (*stale) {
      if ((*stale)->scene())
        (*stale)->scene()->removeItem(*stale);
      delete *stale;
      *stale = nullptr;
    }
  }
  delete currentStroke_;
  currentStroke_ = nullptr;
  if (createsItems(currentShape_) && !activeLayerAcceptsNewItems())
    return;
  if (!rasterVectorHintShown_ && currentShape_ != Pen &&
      currentShape_ != Highlighter && currentShape_ != Fill &&
      createsItems(currentShape_) && layerManager_ &&
      layerManager_->activeLayer() &&
      layerManager_->activeLayer()->type() == Layer::Type::Raster) {
    // Only the pen and highlighter paint pixels; say so once instead of
    // letting a shape on a "pixel" layer look like a bug.
    rasterVectorHintShown_ = true;
    emit statusMessage(tr("Shapes, text and diagrams stay editable vector "
                          "objects, even on a raster layer. The Pen and "
                          "Highlighter paint pixels there."));
  }
  startPoint_ = sp;
  switch (currentShape_) {
  case Text:
    createTextItem((snapToGrid_ || snapToObject_) ? snapPoint(sp) : sp);
    break;
  case Mermaid:
    createMermaidItem((snapToGrid_ || snapToObject_) ? snapPoint(sp) : sp);
    break;
  case Fill:
    fillAt(sp);
    break;
  case ColorSelect:
    selectByColorAt(sp, event->modifiers());
    break;
  case Eraser:
    beginEraseStroke();
    eraseAt(sp);
    break;
  case PixelEraser:
    beginPixelErase();
    pixelEraseAt(sp);
    break;
  case Pen: {
    // On a raster layer the pen paints pixels instead of creating paths.
    if (beginRasterStroke(sp, currentPen_))
      break;
    if (brushTip_.shape() != BrushTipShape::Round) {
      // Chisel, stamp and textured strokes, as on PDF pages.
      currentStroke_ = new BrushStrokeItem(brushTip_, currentPen_.widthF(),
                                           currentPen_.color(),
                                           currentPen_.color().alphaF());
      currentStroke_->setFlags(QGraphicsItem::ItemIsSelectable |
                               QGraphicsItem::ItemIsMovable);
      currentStroke_->setZValue(1e8 - 1);
      scene_->addItem(currentStroke_);
      currentStroke_->addPoint(sp);
      break;
    }
    currentPath_ = new QGraphicsPathItem();
    if (pressureSensitive_ && tabletActive_) {
      // Use a no-stroke pen and fill with the pen color for pressure strokes
      currentPath_->setPen(Qt::NoPen);
      currentPath_->setBrush(currentPen_.color());
    } else {
      currentPath_->setPen(currentPen_);
    }
    currentPath_->setFlags(QGraphicsItem::ItemIsSelectable |
                           QGraphicsItem::ItemIsMovable);
    QPainterPath p;
    p.moveTo(sp);
    currentPath_->setPath(p);
    scene_->addItem(currentPath_);
    pointBuffer_.clear();
    pressureBuffer_.clear();
    pressureCommitted_ = QPainterPath();
    pointBuffer_.append(sp);
    if (pressureSensitive_ && tabletActive_) {
      pressureBuffer_.append(tabletPressure_);
    }
    // Undo entry is pushed on release so clicks don't commit invisible
    // zero-length items into scene/history.
  } break;
  case Highlighter: {
    // Like the pen, the highlighter paints pixels on a raster layer.
    if (beginRasterStroke(sp, makeHighlighterPen(currentPen_)))
      break;
    currentPath_ = new QGraphicsPathItem();
    currentPath_->setPen(makeHighlighterPen(currentPen_));
    currentPath_->setData(AppConstants::HighlighterDataKey, true);
    currentPath_->setFlags(QGraphicsItem::ItemIsSelectable |
                           QGraphicsItem::ItemIsMovable);
    QPainterPath p;
    p.moveTo(sp);
    currentPath_->setPath(p);
    scene_->addItem(currentPath_);
    pointBuffer_.clear();
    pressureBuffer_.clear();
    pressureCommitted_ = QPainterPath();
    pointBuffer_.append(sp);
  } break;
  case Diamond: {
    auto di =
        new QGraphicsPolygonItem(diamondIn(QRectF(startPoint_, startPoint_)));
    di->setPen(shapePen());
    di->setBrush(newShapeBrush());
    di->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
    scene_->addItem(di);
    tempShapeItem_ = di;
  } break;
  case Rectangle: {
    auto ri = new BoxItem(QRectF(startPoint_, startPoint_));
    ri->setCornerRadius(newCornerRadius());
    ri->setPen(shapePen());
    ri->setBrush(newShapeBrush());
    ri->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
    scene_->addItem(ri);
    tempShapeItem_ = ri;
  } break;
  case Arrow: {
    auto li = new QGraphicsLineItem(QLineF(startPoint_, startPoint_));
    li->setPen(shapePen());
    li->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
    scene_->addItem(li);
    tempShapeItem_ = li;
  } break;
  case Wire: {
    int pinIdx = -1;
    ElectronicsElementItem *elem = findElectronicsElementNear(sp, pinIdx);
    if (elem && pinIdx >= 0) {
      wireSrcElem_ = elem;
      wireSrcPin_ = pinIdx;
      QPointF pinPos = elem->pinScenePos(pinIdx);
      // Manhattan-routed preview path (initially degenerate)
      auto *tp = new QGraphicsPathItem();
      tp->setPen(QPen(QColor("#22d3ee"), 1.6, Qt::DashLine));
      tp->setZValue(1e8);
      scene_->addItem(tp);
      wireTempPath_ = tp;
    } else {
      emit statusMessage(tr("Drag from one connection pin to another."));
    }
  } break;
  case CurvedArrow: {
    curvedArrowManualFlip_ = (event->modifiers() & Qt::ShiftModifier);
    curvedArrowAutoBendEnabled_ = !curvedArrowManualFlip_;
    curvedArrowShiftWasDown_ = curvedArrowManualFlip_;
    Qt::KeyboardModifiers modifiers = effectiveCurvedArrowModifiers(
        event->modifiers(), curvedArrowAutoBendEnabled_,
        curvedArrowManualFlip_);

    auto *pi = new QGraphicsPathItem();
    pi->setPen(shapePen());
    pi->setData(AppConstants::CurveDataKey, true);
    pi->setBrush(Qt::NoBrush);
    pi->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
    pi->setPath(curvedArrowPath(startPoint_, startPoint_, modifiers,
                                qMax<qreal>(8.0, currentPen_.widthF() * 4.0)));
    scene_->addItem(pi);
    tempShapeItem_ = pi;
  } break;
  case Circle: {
    auto ei = new QGraphicsEllipseItem(QRectF(startPoint_, startPoint_));
    ei->setPen(shapePen());
    ei->setBrush(newShapeBrush());
    ei->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
    scene_->addItem(ei);
    tempShapeItem_ = ei;
  } break;
  case Line: {
    auto li = new Attachments::PlainLine(QLineF(startPoint_, startPoint_));
    li->setPen(shapePen());
    li->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
    scene_->addItem(li);
    tempShapeItem_ = li;
  } break;
  default:
    QGraphicsView::mousePressEvent(event);
    break;
  }
  // Show in-progress previews above existing content; committing the item
  // assigns its real z-value within the active layer.
  if (tempShapeItem_)
    tempShapeItem_->setZValue(1e8 - 1);
  if (currentPath_)
    currentPath_->setZValue(1e8 - 1);
}

void Canvas::mouseMoveEvent(QMouseEvent *event) {
  if (!event)
    return;
  if (!scene_) {
    QGraphicsView::mouseMoveEvent(event);
    return;
  }
  if (viewPanButton_ != Qt::NoButton) {
    if (event->buttons() & viewPanButton_) {
      const QPoint delta = event->pos() - lastPanPoint_.toPoint();
      lastPanPoint_ = event->pos();
      panBy(delta);
      return;
    }
    viewPanButton_ = Qt::NoButton; // release lost
    viewport()->unsetCursor();
  }
  if (!(event->buttons() & Qt::LeftButton)) {
    // The release was lost (Alt-Tab, a popup): keep what was done so far.
    finishHeldGesture();
    leftButtonDown_ = false;
    ignoreUntilRelease_ = false;
  } else if (ignoreUntilRelease_) {
    return;
  } else if (leftButtonDown_) {
    lastDragPos_ = event->pos();
    lastDragModifiers_ = event->modifiers();
  }
  QPointF cp = mapToScene(event->pos());
  // Apply snapping for shape tools during drawing
  if ((snapToGrid_ || snapToObject_) &&
      (currentShape_ == Rectangle || currentShape_ == Diamond ||
       currentShape_ == Circle || currentShape_ == Line ||
       currentShape_ == Arrow || currentShape_ == CurvedArrow ||
       currentShape_ == Bezier || currentShape_ == TextOnPath)) {
    cp = snapPoint(cp);
  }
  emit cursorPositionChanged(cp);

  if (isAreaTool()) {
    if (event->buttons() & Qt::LeftButton)
      areaMove(cp, event->modifiers());
    return;
  }

  if (activePathTool_) {
    activePathTool_->mouseMoveEvent(event, cp);
    event->accept();
    return;
  }

  // Emit measurement when drawing shapes (only when we have a valid start
  // point)
  if (measurementToolEnabled_ && (event->buttons() & Qt::LeftButton) &&
      tempShapeItem_) {
    if (currentShape_ == Rectangle || currentShape_ == Diamond ||
        currentShape_ == Circle || currentShape_ == Line ||
        currentShape_ == Arrow || currentShape_ == CurvedArrow) {
      emit measurementUpdated(calculateDistance(startPoint_, cp));
    }
  }

  if (currentShape_ == LassoSelection) {
    if (lassoDrawing_ && (event->buttons() & Qt::LeftButton) &&
        lassoPathItem_) {
      lassoPoints_.append(cp);
      QPainterPath path;
      path.moveTo(lassoPoints_.first());
      for (int i = 1; i < lassoPoints_.size(); ++i) {
        path.lineTo(lassoPoints_.at(i));
      }
      path.lineTo(lassoPoints_.first());
      lassoPathItem_->setPath(path);
    }
    return;
  }

  if (currentShape_ == Selection) {
    if (endDrag_) {
      moveEndDrag(mapToScene(event->pos()), event->modifiers());
      return;
    }
    if (!(event->buttons() & Qt::LeftButton))
      updateEndCursor(event->pos());
    if (nearDrag_ && (event->buttons() & Qt::LeftButton)) {
      nearDragMoved_ = nearDragMoved_ ||
                       (event->pos() - nearDragPressPos_).manhattanLength() >=
                           QApplication::startDragDistance();
      if (nearDragMoved_ && trackingSelectionMove_ && itemStore()) {
        const QPointF delta = mapToScene(event->pos()) - nearDragOrigin_;
        for (auto it = selectionMoveStartPositions_.cbegin();
             it != selectionMoveStartPositions_.cend(); ++it) {
          if (QGraphicsItem *item = itemStore()->item(it.key()))
            item->setPos(it.value() + delta);
        }
      }
    } else {
      QGraphicsView::mouseMoveEvent(event);
    }
    // Shift keeps a move horizontal or vertical. Qt recomputes positions
    // from the drag origin each time, so releasing Shift undoes the lock.
    if (trackingSelectionMove_ && (event->buttons() & Qt::LeftButton) &&
        (event->modifiers() & Qt::ShiftModifier) && itemStore()) {
      for (auto it = selectionMoveStartPositions_.cbegin();
           it != selectionMoveStartPositions_.cend(); ++it) {
        QGraphicsItem *item = itemStore()->item(it.key());
        if (!item)
          continue;
        const QPointF moved = item->pos() - it.value();
        if (qAbs(moved.x()) >= qAbs(moved.y()))
          item->setPos(item->pos().x(), it.value().y());
        else
          item->setPos(it.value().x(), item->pos().y());
      }
    }
    // With snap to grid, move by whole grid steps: what was on the grid
    // stays on it.
    if (snapToGrid_ && trackingSelectionMove_ &&
        (event->buttons() & Qt::LeftButton) && itemStore()) {
      for (auto it = selectionMoveStartPositions_.cbegin();
           it != selectionMoveStartPositions_.cend(); ++it) {
        if (QGraphicsItem *item = itemStore()->item(it.key()))
          item->setPos(it.value() + snapToGridPoint(item->pos() - it.value()));
      }
    }
    updateAttachments(); // arrows and labels follow their shapes
    // Update handle positions AFTER Qt has moved the items (via
    // QGraphicsView::mouseMoveEvent).  The sceneEventFilter alone is
    // insufficient because it fires BEFORE the item position changes.
    if ((event->buttons() & Qt::LeftButton) && !transformHandles_.isEmpty()) {
      for (TransformHandleItem *handle : transformHandles_) {
        if (handle)
          handle->updateHandles();
      }
    }
    return;
  }
  if (currentShape_ == Pan && isPanning_) {
    // Guard against a lost release (window deactivation, popup swallowing the
    // event): stop scrolling as soon as no button is held.
    if (!(event->buttons() & Qt::LeftButton)) {
      isPanning_ = false;
      setCursor(Qt::OpenHandCursor);
      return;
    }
    QPointF d = event->pos() - lastPanPoint_;
    lastPanPoint_ = event->pos();
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
    return;
  }
  switch (currentShape_) {
  case Pen:
  case Highlighter:
    if (rasterStrokeActive_) {
      if (event->buttons() & Qt::LeftButton)
        continueRasterStroke(cp);
      break;
    }
    if (event->buttons() & Qt::LeftButton) {
      if (currentStroke_)
        currentStroke_->addPoint(cp);
      else if (currentShape_ == Pen && pressureSensitive_ && tabletActive_)
        addPressurePoint(cp, tabletPressure_);
      else
        addPoint(cp);
    }
    break;
  case Eraser:
    if (event->buttons() & Qt::LeftButton)
      eraseAt(cp);
    updateEraserPreview(cp);
    break;
  case PixelEraser:
    if (event->buttons() & Qt::LeftButton)
      pixelEraseAt(cp);
    updateEraserPreview(cp);
    break;
  case Rectangle:
  case Diamond:
  case Circle:
  case Line:
  case Arrow:
    // Only reshape while the left button is actually held; otherwise a lost
    // release would make the preview follow the cursor forever.
    if (tempShapeItem_ && (event->buttons() & Qt::LeftButton))
      updateShapePreview(cp, event->modifiers());
    break;
  case Wire: {
    // Update pin-highlight ring
    int hovPin = -1;
    ElectronicsElementItem *hovElem = findElectronicsElementNear(cp, hovPin);
    if (hovElem && hovPin >= 0) {
      QPointF hp = hovElem->pinScenePos(hovPin);
      if (!pinHighlight_) {
        pinHighlight_ = new QGraphicsEllipseItem(-6, -6, 12, 12);
        pinHighlight_->setPen(QPen(QColor("#22d3ee"), 1.6));
        pinHighlight_->setBrush(Qt::NoBrush);
        pinHighlight_->setZValue(1e8);
        scene_->addItem(pinHighlight_);
      }
      pinHighlight_->setPos(hp);
      pinHighlight_->setVisible(true);
    } else if (pinHighlight_) {
      pinHighlight_->setVisible(false);
    }
    // Update Manhattan-routed preview (only while actively dragging a wire)
    if (wireTempPath_ && wireSrcElem_ && (event->buttons() & Qt::LeftButton)) {
      PinDir srcDir = wireSrcElem_->pinDir(wireSrcPin_);
      QPointF srcPos = wireSrcElem_->pinScenePos(wireSrcPin_);
      // If hovering over a valid destination pin, route to it exactly;
      // otherwise route toward the cursor assuming Right direction.
      PinDir dstDir = PinDir::Right;
      QPointF dstPos = cp;
      if (hovElem && hovPin >= 0 &&
          !(hovElem == wireSrcElem_ && hovPin == wireSrcPin_)) {
        dstDir = hovElem->pinDir(hovPin);
        dstPos = hovElem->pinScenePos(hovPin);
      } else {
        // Guess direction from cursor relative to source
        if (cp.x() < srcPos.x())
          dstDir = PinDir::Right; // cursor is left → wire arrives from right
        else
          dstDir = PinDir::Left;
      }
      wireTempPath_->setPath(
          WireItem::routeManhattan(srcPos, srcDir, dstPos, dstDir));
    }
  } break;
  case CurvedArrow:
    if (tempShapeItem_ && (event->buttons() & Qt::LeftButton)) {
      const bool shiftDown = (event->modifiers() & Qt::ShiftModifier);
      if (shiftDown && !curvedArrowShiftWasDown_) {
        curvedArrowManualFlip_ = !curvedArrowManualFlip_;
        curvedArrowAutoBendEnabled_ = false;
      }
      curvedArrowShiftWasDown_ = shiftDown;

      Qt::KeyboardModifiers modifiers = effectiveCurvedArrowModifiers(
          event->modifiers(), curvedArrowAutoBendEnabled_,
          curvedArrowManualFlip_);
      auto *pathItem = dynamic_cast<QGraphicsPathItem *>(tempShapeItem_);
      if (pathItem) {
        pathItem->setPath(
            curvedArrowPath(startPoint_, cp, modifiers,
                            qMax<qreal>(8.0, currentPen_.widthF() * 4.0)));
      }
    }
    break;
  default:
    QGraphicsView::mouseMoveEvent(event);
    break;
  }
}

void Canvas::selectWhatWasDrawn() {
  const ItemId id = lastDrawn_;
  emit selectToolWanted();
  if (currentShape_ != Selection)
    setShape(QStringLiteral("Selection"));
  QGraphicsItem *item = itemStore() ? itemStore()->item(id) : nullptr;
  if (!item)
    return;
  scene_->clearSelection();
  item->setSelected(true);
}

void Canvas::mouseReleaseEvent(QMouseEvent *event) {
  if (!event)
    return;
  if (!scene_) {
    QGraphicsView::mouseReleaseEvent(event);
    return;
  }
  if (viewPanButton_ != Qt::NoButton) {
    if (event->button() == viewPanButton_) {
      viewPanButton_ = Qt::NoButton;
      if (spaceHeld_)
        viewport()->setCursor(Qt::OpenHandCursor);
      else
        viewport()->unsetCursor();
    }
    return;
  }
  // Only finish tool gestures for the button that started them; a
  // right/middle-button release must not commit an in-progress drawing.
  if (event->button() != Qt::LeftButton) {
    QGraphicsView::mouseReleaseEvent(event);
    return;
  }
  leftButtonDown_ = false;
  if (ignoreUntilRelease_) {
    ignoreUntilRelease_ = false;
    if (currentShape_ == Selection) {
      // Lets Qt (and a transform handle) drop their mouse grab.
      QGraphicsView::mouseReleaseEvent(event);
      setDragMode(QGraphicsView::RubberBandDrag);
      updateTransformHandles();
    }
    return;
  }

  QPointF ep = mapToScene(event->pos());
  // Apply snapping for shape tools
  if ((snapToGrid_ || snapToObject_) &&
      (currentShape_ == Rectangle || currentShape_ == Diamond ||
       currentShape_ == Circle || currentShape_ == Line ||
       currentShape_ == Arrow || currentShape_ == CurvedArrow ||
       currentShape_ == Bezier || currentShape_ == TextOnPath)) {
    ep = snapPoint(ep);
  }

  // Clear snap guides on release
  hasActiveSnap_ = false;
  viewport()->update();

  lastDrawn_ = ItemId();
  const bool oneShape = currentShape_ == Rectangle ||
                        currentShape_ == Diamond || currentShape_ == Circle ||
                        currentShape_ == Line || currentShape_ == Arrow ||
                        currentShape_ == CurvedArrow;
  const auto handOver = qScopeGuard([this, oneShape]() {
    if (oneShape && returnToSelect_ && lastDrawn_.isValid())
      selectWhatWasDrawn();
  });

  if (isAreaTool()) {
    areaRelease(ep);
    return;
  }

  if (activePathTool_) {
    activePathTool_->mouseReleaseEvent(event, ep);
    event->accept();
    return;
  }

  // Pair with presses forwarded into an open inline editor.
  if (currentShape_ == Text || currentShape_ == Mermaid) {
    QGraphicsView::mouseReleaseEvent(event);
    return;
  }

  if (currentShape_ == LassoSelection) {
    if (lassoDrawing_) {
      lassoDrawing_ = false;

      // Build closed polygon path
      QPainterPath selectionPath;
      if (lassoPoints_.size() >= 3) {
        selectionPath.moveTo(lassoPoints_.first());
        for (int i = 1; i < lassoPoints_.size(); ++i) {
          selectionPath.lineTo(lassoPoints_.at(i));
        }
        selectionPath.closeSubpath();
      }

      // Remove visual overlay
      if (lassoPathItem_) {
        scene_->removeItem(lassoPathItem_);
        delete lassoPathItem_;
        lassoPathItem_ = nullptr;
      }

      // A click (no loop drawn) picks the object under the pointer.
      const QRect drawn =
          mapFromScene(selectionPath.boundingRect()).boundingRect();
      if (selectionPath.isEmpty() ||
          (drawn.width() <= 4 && drawn.height() <= 4)) {
        selectionPath = QPainterPath();
        if (QGraphicsItem *clicked = selectableCanvasItemNearViewportPos(
                event->pos(), SELECTION_FALLBACK_RADIUS_PX))
          clicked->setSelected(true);
      }

      // Select items inside the lasso
      if (!selectionPath.isEmpty()) {
        const QList<QGraphicsItem *> allItems = scene_->items();
        selectInBatch(scene_, [&]() {
          for (QGraphicsItem *item : allItems) {
            if (!item)
              continue;
            if (item == eraserPreview_ || item == backgroundImage_ ||
                item == colorSelectionOverlay_)
              continue;
            if (!(item->flags() & QGraphicsItem::ItemIsSelectable))
              continue;
            if (!item->isVisible())
              continue; // never select content on hidden layers
            QPainterPath mappedPath = item->mapFromScene(selectionPath);
            if (item->shape().intersects(mappedPath)) {
              item->setSelected(true);
            }
          }
        });
      }

      lassoPoints_.clear();
    }
    return;
  }
  if (currentShape_ == Selection) {
    if (endDrag_) {
      finishEndDrag();
      return;
    }
    const bool banded = !nearDrag_ &&
                        dragMode() == QGraphicsView::RubberBandDrag &&
                        (event->pos() - bandPressPos_).manhattanLength() >=
                            QApplication::startDragDistance();
    if (nearDrag_)
      nearDrag_ = false; // Qt never saw this press
    else
      QGraphicsView::mouseReleaseEvent(event);
    if (banded)
      deselectMissedArrows(QRect(bandPressPos_, event->pos()).normalized());
    if (QGraphicsItem *frame = framePress_.isValid() && itemStore()
                                   ? itemStore()->item(framePress_)
                                   : nullptr) {
      const QRect band = QRect(bandPressPos_, event->pos()).normalized();
      if (!banded) {
        scene_->clearSelection();
        frame->setSelected(true);
      } else if (!mapToScene(band).boundingRect().contains(
                     frame->sceneBoundingRect())) {
        frame->setSelected(false); // the band was drawn within it
      }
    }
    framePress_ = ItemId();
    setDragMode(QGraphicsView::RubberBandDrag);
    // Final handle sync after drag completes.
    if (!transformHandles_.isEmpty()) {
      for (TransformHandleItem *handle : transformHandles_) {
        if (handle)
          handle->updateHandles();
      }
    }

    if (viewport()->cursor().shape() == Qt::DragCopyCursor)
      viewport()->unsetCursor();
    if (!(event->modifiers() & Qt::AltModifier) || !duplicateDraggedItems())
      commitSelectionMove();
    return;
  }
  if (currentShape_ == Pan) {
    isPanning_ = false;
    setCursor(Qt::OpenHandCursor);
    return;
  }
  if (currentShape_ == Arrow && tempShapeItem_) {
    if (event->modifiers() & Qt::ShiftModifier)
      ep = constrainedLineEnd(startPoint_, ep);
    // tempShapeItem_ added with addItem - removeItem doesn't delete, so we
    // delete manually
    scene_->removeItem(tempShapeItem_);
    delete tempShapeItem_;
    tempShapeItem_ = nullptr;
    setAttachHints({});
    // A plain click would commit an invisible zero-length arrow (plus undo
    // entry), like the degenerate-shape guard used for other shapes.
    if (QLineF(startPoint_, ep).length() >= kDegenerateShapeEpsilon)
      drawArrow(startPoint_, ep, !(event->modifiers() & Qt::ControlModifier));
    return;
  }
  if (currentShape_ == Wire) {
    // Save source state before cleanup resets it.
    ElectronicsElementItem *srcElem = wireSrcElem_;
    int srcPin = wireSrcPin_;
    // Clean up preview and highlight.
    cleanupTransientToolState();
    // If we started from a valid pin, try to find a destination pin.
    if (srcElem && srcPin >= 0) {
      int dstPinIdx = -1;
      ElectronicsElementItem *dstElem =
          findElectronicsElementNear(ep, dstPinIdx);
      if (dstElem && dstPinIdx >= 0 &&
          !(dstElem == srcElem && dstPinIdx == srcPin) &&
          !wireAlreadyExists(srcElem, srcPin, dstElem, dstPinIdx)) {
        auto *wire = new WireItem(srcElem, srcPin, dstElem, dstPinIdx);
        scene_->addItem(wire);
        addDrawAction(wire);
        emit canvasModified();
      }
    }
    return;
  }
  if (currentShape_ == CurvedArrow && tempShapeItem_) {
    Qt::KeyboardModifiers modifiers = effectiveCurvedArrowModifiers(
        event->modifiers(), curvedArrowAutoBendEnabled_,
        curvedArrowManualFlip_);
    scene_->removeItem(tempShapeItem_);
    delete tempShapeItem_;
    tempShapeItem_ = nullptr;
    if (QLineF(startPoint_, ep).length() >= kDegenerateShapeEpsilon)
      drawCurvedArrow(startPoint_, ep, modifiers);
    curvedArrowAutoBendEnabled_ = true;
    curvedArrowManualFlip_ = false;
    curvedArrowShiftWasDown_ = false;
    return;
  }
  // Commit deferred undo entries for click-drag shapes.
  if ((currentShape_ == Rectangle || currentShape_ == Diamond ||
       currentShape_ == Circle || currentShape_ == Line) &&
      tempShapeItem_) {
    // Where and how the button was let go, which may differ from the last
    // move.
    updateShapePreview(ep, event->modifiers());
    QGraphicsItem *committed = tempShapeItem_;
    tempShapeItem_ = nullptr;
    // A plain click must not leave an invisible zero-size item behind.
    if (QLineF(startPoint_, ep).length() < kDegenerateShapeEpsilon) {
      scene_->removeItem(committed);
      delete committed;
      return;
    }
    addDrawAction(committed);
    return;
  }
  if (rasterStrokeActive_) {
    endRasterStroke();
    return;
  }
  if (currentStroke_) {
    currentStroke_->addPoint(ep);
    currentStroke_->finishStroke();
    addDrawAction(currentStroke_);
    currentStroke_ = nullptr;
    tabletActive_ = false;
    return;
  }
  if (currentShape_ == Pen || currentShape_ == Highlighter) {
    if (currentPath_) {
      const bool pressureStroke = currentPath_->pen().style() == Qt::NoPen;
      QPainterPath path = currentPath_->path();
      if (pointBuffer_.size() <= 1) {
        // A single-sample stroke (plain click) still produces a visible dot.
        const QPointF pt =
            pointBuffer_.isEmpty() ? startPoint_ : pointBuffer_.constFirst();
        if (pressureStroke) {
          // Filled outline stroke: a zero-length line would be invisible.
          const qreal r = qMax<qreal>(0.5, currentPen_.widthF() * 0.5);
          path.addEllipse(pt, r, r);
        } else {
          path.lineTo(pt + QPointF(0.01, 0.01));
        }
      } else if (!pressureStroke) {
        // The spline trails the pointer by a few samples: draw the rest, or
        // short flicks stay invisible and every stroke ends short.
        int drawn = -1;
        for (int i = pointBuffer_.size() - 1; i >= 0; --i) {
          if (QLineF(pointBuffer_.at(i), path.currentPosition()).length() <
              0.01) {
            drawn = i;
            break;
          }
        }
        if (drawn < 0) {
          path.lineTo(pointBuffer_.constLast());
        } else {
          for (int i = drawn + 1; i < pointBuffer_.size(); ++i)
            path.lineTo(pointBuffer_.at(i));
        }
      }
      currentPath_->setPath(path);
      addDrawAction(currentPath_);
    }
    currentPath_ = nullptr;
    pointBuffer_.clear();
    pressureBuffer_.clear();
    pressureCommitted_ = QPainterPath();
    tabletActive_ = false;
    return;
  }
  if (currentShape_ == Eraser) {
    endEraseStroke();
    return;
  }
  if (currentShape_ == PixelEraser) {
    endPixelErase();
    return;
  }
  tempShapeItem_ = nullptr;
}

void Canvas::mouseDoubleClickEvent(QMouseEvent *event) {
  if (!event)
    return;
  // Double-click finishes a multi-click path gesture.
  if (activePathTool_ && event->button() == Qt::LeftButton) {
    activePathTool_->mouseDoubleClickEvent(event, mapToScene(event->pos()));
    event->accept();
    return;
  }
  if (currentShape_ == Selection && event->button() == Qt::LeftButton) {
    QGraphicsItem *under = itemAt(event->pos());
    QGraphicsItem *target =
        under && under->type() == TransformHandleItem::Type
            ? nullptr
            : selectableCanvasItemAtViewportPos(event->pos());
    if (target && !isItemLocked(target) && Attachments::isShape(target) &&
        !dynamic_cast<ArchitectureElementItem *>(target)) {
      editShapeLabel(target);
      event->accept();
      return;
    }
    if (target && !isItemLocked(target) && Attachments::asConnector(target)) {
      editLineLabel(target);
      event->accept();
      return;
    }
    if (target && !isItemLocked(target) && editElementName(target)) {
      event->accept();
      return;
    }
    if (target && editGroupedText(event->pos())) {
      event->accept();
      return;
    }
    // Editing a label keeps it in the middle of its shape.
    if (target && Attachments::isLabel(target))
      rememberLabel(target);
  }
  // Double-click on empty canvas types there, without switching tools.
  if (currentShape_ == Selection && event->button() == Qt::LeftButton &&
      !selectableCanvasItemNearViewportPos(event->pos(),
                                           SELECTION_FALLBACK_RADIUS_PX)) {
    QGraphicsItem *hit = itemAt(event->pos());
    const bool onHandle = hit && hit->type() == TransformHandleItem::Type;
    while (hit && !dynamic_cast<LatexTextItem *>(hit) &&
           !dynamic_cast<MermaidTextItem *>(hit))
      hit = hit->parentItem();
    if (!hit && !onHandle) {
      finishInlineEditing();
      if (activeLayerAcceptsNewItems()) {
        scene_->clearSelection();
        createTextItem(mapToScene(event->pos()));
      }
      event->accept();
      return;
    }
  }
  // A fast second click arrives as a double-click. Only the selection tools
  // give it a meaning (editing text/diagrams); for drawing tools handle it
  // as a new press, or quick successive strokes/shapes would be dropped.
  if (currentShape_ != Selection && currentShape_ != LassoSelection) {
    // ...except inside an open inline editor, where a double-click selects
    // a word.
    if (currentShape_ == Text || currentShape_ == Mermaid) {
      QGraphicsItem *hit = itemAt(event->pos());
      while (hit && !dynamic_cast<LatexTextItem *>(hit) &&
             !dynamic_cast<MermaidTextItem *>(hit))
        hit = hit->parentItem();
      auto *text = dynamic_cast<LatexTextItem *>(hit);
      auto *mermaid = dynamic_cast<MermaidTextItem *>(hit);
      if ((text && text->isEditing()) || (mermaid && mermaid->isEditing())) {
        QGraphicsView::mouseDoubleClickEvent(event);
        return;
      }
    }
    mousePressEvent(event);
    return;
  }
  QGraphicsView::mouseDoubleClickEvent(event);
}

void Canvas::keyPressEvent(QKeyEvent *event) {
  if (!event) {
    return;
  }
  // Enter commits and Escape discards an in-progress path gesture; when no
  // gesture is running the keys keep their window-level meaning.
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    if (finishActiveGesture()) {
      event->accept();
      return;
    }
  } else if (event->key() == Qt::Key_Escape) {
    if (cancelActiveGesture()) {
      event->accept();
      return;
    }
  }
  if (hasArea() && !isTyping()) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      runAreaCommand(RegionBar::Command::Crop);
      event->accept();
      return;
    }
    if (event->key() == Qt::Key_Escape) {
      clearArea();
      event->accept();
      return;
    }
  }
  if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier &&
      scene_ && !isTyping()) {
    if (!event->isAutoRepeat()) {
      spaceHeld_ = true;
      if (!hasDragInProgress())
        viewport()->setCursor(Qt::OpenHandCursor);
    }
    event->accept();
    return;
  }
  if (nudgeSelection(event)) {
    event->accept();
    return;
  }
  // Shift / Alt take effect at once, not only on the next pointer move. (The
  // event's own modifiers don't include the key being pressed yet.)
  if (event->key() == Qt::Key_Shift)
    applyDragModifiers(event->modifiers() | Qt::ShiftModifier);
  else if (event->key() == Qt::Key_Alt)
    applyDragModifiers(event->modifiers() | Qt::AltModifier);
  else if (event->key() == Qt::Key_Control)
    applyDragModifiers(event->modifiers() | Qt::ControlModifier);
  QGraphicsView::keyPressEvent(event);
}

void Canvas::tabletEvent(QTabletEvent *event) {
  if (!event)
    return;

  tabletPressure_ = event->pressure();

  switch (event->type()) {
  case QEvent::TabletPress:
    tabletActive_ = true;
    // Do NOT accept: drawing is driven by mouse events, and an accepted
    // tablet event suppresses Qt's synthesized mouse events on some
    // platforms, which would break stylus input entirely.
    event->ignore();
    break;
  case QEvent::TabletMove:
    event->ignore();
    break;
  case QEvent::TabletRelease:
    tabletActive_ = false;
    tabletPressure_ = 1.0;
    event->ignore();
    break;
  default:
    break;
  }

  // Let the mouse events handle the actual drawing;
  // the tablet event just updates pressure state.
  QGraphicsView::tabletEvent(event);
}

void Canvas::updateEraserPreview(const QPointF &pos) {
  if (!eraserPreview_)
    return;
  qreal r = eraserPen_.width() / 2.0;
  eraserPreview_->setRect(pos.x() - r, pos.y() - r, eraserPen_.width(),
                          eraserPen_.width());
  if (!eraserPreview_->isVisible())
    eraserPreview_->show();
}

void Canvas::hideEraserPreview() {
  if (eraserPreview_)
    eraserPreview_->hide();
}

void Canvas::resizeEraserPreview() {
  if (eraserPreview_ && eraserPreview_->isVisible())
    updateEraserPreview(eraserPreview_->rect().center());
}

void Canvas::leaveEvent(QEvent *event) {
  // No eraser ring left behind once the pointer is elsewhere.
  if (!leftButtonDown_)
    hideEraserPreview();
  QGraphicsView::leaveEvent(event);
}

// Internal clipboard format: a JSON array of ProjectSerializer items, so
// copy/paste covers exactly what a project save does (Mermaid, circuit
// elements, brush strokes, opacity, locks...) instead of a hand-kept subset.
static const char kCanvasItemsMime[] = "application/x-fspd-items";

void Canvas::copySelectedItems() {
  if (hasArea()) {
    copyArea();
    return;
  }
  if (!scene_)
    return;
  auto sel = scene_->selectedItems();
  sel.removeAll(eraserPreview_);
  sel.removeAll(backgroundImage_);
  sel.removeAll(colorSelectionOverlay_);
  if (sel.isEmpty())
    return;
  const QJsonArray items = serializeForCopy(withLabels(sel));
  if (items.isEmpty())
    return;
  pasteRepeat_ = -1;
  auto md = new QMimeData();
  md->setData(kCanvasItemsMime,
              QJsonDocument(items).toJson(QJsonDocument::Compact));
  addSelectionImage(md);
  QApplication::clipboard()->setMimeData(md);
}

void Canvas::addSelectionImage(QMimeData *mime) {
  constexpr qreal kMaxSide = 4096.0;
  const QList<QGraphicsItem *> items = exportableSelection();
  QRectF bounds = visibleBounds(items);
  if (bounds.isEmpty())
    return;
  bounds.adjust(-10, -10, 10, 10);
  const qreal scale =
      qMin(1.0, kMaxSide / qMax(bounds.width(), bounds.height()));
  QImage image((bounds.size() * scale).toSize().expandedTo(QSize(1, 1)),
               QImage::Format_ARGB32_Premultiplied);
  // On the canvas colour: white strokes would vanish on a white page.
  image.fill(backgroundColor_);
  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setRenderHint(QPainter::TextAntialiasing);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  // Rendering deselects and reselects; nothing needs to hear about that.
  const bool wasBlocked = scene_->blockSignals(true);
  renderItems(&painter, QRectF(QPointF(), QSizeF(image.size())), bounds, items);
  scene_->blockSignals(wasBlocked);
  painter.end();
  mime->setImageData(image);
}

void Canvas::cutSelectedItems() {
  if (hasArea()) {
    copyArea();
    runAreaCommand(RegionBar::Command::Erase);
    return;
  }
  settleSelectionDrag();
  if (!scene_)
    return;
  auto sel = scene_->selectedItems();
  if (sel.isEmpty())
    return;
  copySelectedItems();
  clearTransformHandles();
  // Wires attached to a cut circuit element would otherwise be left with a
  // detached end (Delete takes them along, so Cut must too).
  sel = withConnectedWires(withLabels(sel));
  auto composite = std::make_unique<CompositeAction>();
  for (auto item : sel) {
    if (!item)
      continue;
    if (item != eraserPreview_ && item != backgroundImage_ &&
        item != colorSelectionOverlay_) {
      auto action = prepareDeleteAction(item);
      if (action) {
        composite->addAction(std::move(action));
      }
      if (sceneController_) {
        sceneController_->removeItem(item, true);
      } else {
        scene_->removeItem(item);
        onItemRemoved(item);
      }
    }
  }
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }
}

void Canvas::pasteItems() {
  // Paste at the pointer if it is over the canvas, else at the view centre.
  const QPoint viewPos = viewport()->mapFromGlobal(QCursor::pos());
  const QPointF target = viewport()->rect().contains(viewPos)
                             ? mapToScene(viewPos)
                             : mapToScene(viewport()->rect().center());
  // Pasting again in the same place cascades, or the copies would hide each
  // other exactly.
  if (pasteRepeat_ >= 0 && QLineF(target, lastPastePos_).length() < 0.5)
    ++pasteRepeat_;
  else
    pasteRepeat_ = 0;
  lastPastePos_ = target;
  pasteAt(target + QPointF(GRID_SIZE, GRID_SIZE) * pasteRepeat_);
}

void Canvas::pasteAt(const QPointF &pasteCenter) {
  settleSelectionDrag();
  if (!scene_)
    return;
  if (!activeLayerAcceptsNewItems())
    return;
  auto md = QApplication::clipboard()->mimeData();
  if (!md)
    return;

  // Handle canvas items format (internal copy/paste) - highest priority
  if (md->hasFormat(kCanvasItemsMime)) {
    const QJsonArray items =
        QJsonDocument::fromJson(md->data(kCanvasItemsMime)).array();
    QList<QGraphicsItem *> pi = deserializeCopies(items);
    auto composite = std::make_unique<CompositeAction>();

    // Compute bounding rect of all deserialized items at their original
    // positions, then shift so the centre lands on the paste target.
    if (!pi.isEmpty()) {
      QRectF bounds;
      for (auto *item : pi) {
        QRectF r = item->sceneBoundingRect();
        bounds = bounds.isNull() ? r : bounds.united(r);
      }
      QPointF offset = pasteCenter - bounds.center();
      for (auto *item : pi) {
        item->setPos(item->pos() + offset);
        scene_->addItem(item);
        auto action = prepareDrawAction(item);
        if (action)
          composite->addAction(std::move(action));
      }
      const QList<QGraphicsItem *> wires = addWireCopies(items, pi);
      for (QGraphicsItem *wire : wires) {
        if (auto action = prepareDrawAction(wire))
          composite->addAction(std::move(action));
      }
      pi.append(wires);
    }

    if (!composite->isEmpty()) {
      addAction(std::move(composite));
      emit canvasModified();
    }
    scene_->clearSelection();
    for (auto i : pi)
      if (i)
        i->setSelected(true);
    return;
  }

  // A picture: from another program, an image file, or our own area copy.
  QImage image;
  if (md->hasImage())
    image = qvariant_cast<QImage>(md->imageData());
  if (image.isNull() && md->hasUrls()) {
    for (const QUrl &url : md->urls()) {
      const QString path = url.toLocalFile();
      if (!url.isLocalFile() || !SUPPORTED_IMAGE_EXTENSIONS.contains(
                                    QFileInfo(path).suffix().toLower()))
        continue;
      QImageReader reader(path);
      reader.setAutoTransform(true);
      image = reader.read();
      if (!image.isNull())
        break;
    }
  }
  // Raw image MIME formats (e.g. image/png on some platforms)
  for (const QString &mimeType : CLIPBOARD_IMAGE_MIME_TYPES) {
    if (image.isNull() && md->hasFormat(mimeType))
      image.loadFromData(md->data(mimeType));
  }
  if (!image.isNull()) {
    // A part copied from a drawing comes back at the size it had there.
    const qreal scale = md->data(kPictureScaleMime).toDouble();
    if (QGraphicsPixmapItem *item = insertImage(image, pasteCenter)) {
      if (scale > 0 && (item->flags() & QGraphicsItem::ItemIsMovable)) {
        item->setTransform(QTransform::fromScale(scale, scale));
        item->setPos(pasteCenter -
                     QPointF(image.width(), image.height()) * scale / 2.0);
        updateTransformHandles();
      }
    }
    return;
  }

  // Handle plain text from clipboard (external paste) - lowest priority
  if (md->hasText()) {
    QString text = md->text().trimmed();
    if (text.isEmpty())
      return;

    auto *textItem = new LatexTextItem();
    textItem->setText(text);
    textItem->setFont(QFont("Arial", qMax(12, currentPen_.width() * 3)));
    textItem->setTextColor(currentPen_.color());
    textItem->setPos(pasteCenter);
    scene_->addItem(textItem);
    addDrawAction(textItem);

    scene_->clearSelection();
    textItem->setSelected(true);
    emit canvasModified();
    return;
  }

  // Unsupported clipboard content - silently ignore
}

void Canvas::addPoint(const QPointF &point) {
  if (!currentPath_)
    return;
  // Cull samples closer than MIN_POINT_DISTANCE: mouse move events can fire
  // at very high rates, and every accepted sample triggers a full path copy.
  if (!pointBuffer_.isEmpty() &&
      QLineF(pointBuffer_.last(), point).length() < MIN_POINT_DISTANCE)
    return;
  pointBuffer_.append(point);
  const int mpr = 4;
  if (pointBuffer_.size() >= mpr) {
    QPointF p0 = pointBuffer_.at(pointBuffer_.size() - mpr);
    QPointF p1 = pointBuffer_.at(pointBuffer_.size() - mpr + 1);
    QPointF p2 = pointBuffer_.at(pointBuffer_.size() - mpr + 2);
    QPointF p3 = pointBuffer_.at(pointBuffer_.size() - mpr + 3);
    QPainterPath path = currentPath_->path();
    path.cubicTo(p1 + (p2 - p0) / 6.0, p2 - (p3 - p1) / 6.0, p2);
    currentPath_->setPath(path);
  }
  if (pointBuffer_.size() > mpr)
    pointBuffer_.removeFirst();
}

void Canvas::addPressurePoint(const QPointF &point, qreal pressure) {
  if (!currentPath_)
    return;

  if (pointBuffer_.isEmpty()) {
    pointBuffer_.append(point);
    pressureBuffer_.append(pressure);
    return;
  }

  QPointF prev = pointBuffer_.last();
  qreal dist = QLineF(prev, point).length();
  if (dist < MIN_POINT_DISTANCE)
    return;

  pointBuffer_.append(point);
  pressureBuffer_.append(pressure);

  // Build the filled stroke outline from the accumulated points
  if (pointBuffer_.size() < 2)
    return;

  QPainterPath outline = pressureOutline(0, pointBuffer_.size());
  if (outline.isEmpty())
    return;

  // Keep a sliding window to avoid rebuilding an ever-growing outline, but
  // freeze the part that leaves the window into pressureCommitted_ first -
  // otherwise the beginning of long strokes vanished while drawing.
  if (pointBuffer_.size() > MAX_PRESSURE_BUFFER_SIZE) {
    // +1 overlaps the frozen prefix with the live part so there's no gap.
    pressureCommitted_.addPath(
        pressureOutline(0, PRESSURE_BUFFER_TRIM_SIZE + 1));
    pointBuffer_.remove(0, PRESSURE_BUFFER_TRIM_SIZE);
    pressureBuffer_.remove(0, PRESSURE_BUFFER_TRIM_SIZE);
    outline = pressureOutline(0, pointBuffer_.size());
  }

  QPainterPath full = pressureCommitted_;
  full.addPath(outline);
  // Overlapping pieces must not cancel each other out (odd-even filling).
  full.setFillRule(Qt::WindingFill);
  currentPath_->setPath(full);
}

QPainterPath Canvas::pressureOutline(int begin, int end) const {
  QPainterPath outline;
  end = qMin(end, static_cast<int>(pointBuffer_.size()));
  if (end - begin < 2)
    return outline;
  QVector<QPointF> leftSide;
  QVector<QPointF> rightSide;
  for (int i = begin; i < end; ++i) {
    qreal p = pressureBuffer_.at(i);
    qreal w =
        currentPen_.widthF() * qBound(MIN_PRESSURE_THRESHOLD, p, 1.0) * 0.5;

    QPointF dir;
    if (i == begin) {
      dir = pointBuffer_.at(i + 1) - pointBuffer_.at(i);
    } else if (i == end - 1) {
      dir = pointBuffer_.at(i) - pointBuffer_.at(i - 1);
    } else {
      dir = pointBuffer_.at(i + 1) - pointBuffer_.at(i - 1);
    }

    qreal len = std::sqrt(dir.x() * dir.x() + dir.y() * dir.y());
    if (len < LENGTH_EPSILON)
      continue;

    QPointF normal(-dir.y() / len, dir.x() / len);
    leftSide.append(pointBuffer_.at(i) + normal * w);
    rightSide.append(pointBuffer_.at(i) - normal * w);
  }

  if (leftSide.size() < 2)
    return outline;

  // Closed path: left side forward, right side backward
  outline.moveTo(leftSide.first());
  for (int i = 1; i < leftSide.size(); ++i)
    outline.lineTo(leftSide.at(i));
  for (int i = rightSide.size() - 1; i >= 0; --i)
    outline.lineTo(rightSide.at(i));
  outline.closeSubpath();
  return outline;
}

void Canvas::beginEraseStroke() {
  // One composite undo entry per eraser sweep instead of one per item.
  if (!eraserStrokeAction_)
    eraserStrokeAction_ = std::make_unique<CompositeAction>();
  eraseHasLast_ = false;
}

void Canvas::endEraseStroke(bool discard) {
  eraseHasLast_ = false;
  if (eraserStrokeAction_) {
    if (discard) {
      eraserStrokeAction_->undo();
    } else if (!eraserStrokeAction_->isEmpty()) {
      addAction(std::move(eraserStrokeAction_));
      emit canvasModified();
    }
    eraserStrokeAction_.reset();
  }
}

void Canvas::eraseAt(const QPointF &point) {
  // Object Eraser: deletes whole objects the dab really touches.
  if (!scene_)
    return;
  clearTransformHandles();
  // Hidden and locked layers are off limits.
  QSet<QGraphicsItem *> protectedItems;
  if (layerManager_) {
    for (int i = 0; i < layerManager_->layerCount(); ++i) {
      Layer *layer = layerManager_->layer(i);
      if (layer && (!layer->isVisible() || layer->isLocked())) {
        const QList<QGraphicsItem *> layerItems = layer->items();
        for (QGraphicsItem *layerItem : layerItems)
          protectedItems.insert(layerItem);
      }
    }
  }
  // A picture with things drawn on it is a backdrop: the eraser removes what
  // is on top, never the picture along with it.
  if (!eraseHasLast_) {
    eraseBackdrops_ = annotatedImages();
    if (eraseBackdrops_.contains(findPixmapItemAt(point)))
      emit statusMessage(tr("The eraser leaves a picture that has drawings on "
                            "it. To remove it, select it and press Delete."));
  }
  protectedItems.unite(eraseBackdrops_);
  // Everything between the previous sample and this one: a quick sweep jumps
  // much further than the eraser is wide. Short pieces keep the pixel tests
  // accurate.
  const qreal size = eraserPen_.width();
  const QPointF from = eraseHasLast_ ? eraseLast_ : point;
  eraseLast_ = point;
  eraseHasLast_ = true;
  const int pieces = qMax(1, qCeil(QLineF(from, point).length() / 32.0));
  for (int i = 0; i < pieces; ++i) {
    const QPointF a = from + (point - from) * (qreal(i) / pieces);
    const QPointF b = from + (point - from) * (qreal(i + 1) / pieces);
    QPainterPath dab;
    if (QLineF(a, b).length() < 0.01) {
      dab.addEllipse(b, size / 2, size / 2);
    } else {
      QPainterPath line(a);
      line.lineTo(b);
      QPainterPathStroker stroker;
      stroker.setWidth(size);
      stroker.setCapStyle(Qt::RoundCap);
      dab = stroker.createStroke(line);
      dab.setFillRule(Qt::WindingFill);
    }
    eraseDab(dab, protectedItems);
  }
}

QSet<QGraphicsItem *> Canvas::annotatedImages() const {
  QSet<QGraphicsItem *> backdrops;
  const QList<QGraphicsItem *> all = scene_->items();
  for (QGraphicsItem *image : all) {
    if (!dynamic_cast<QGraphicsPixmapItem *>(image) || image->parentItem() ||
        image == backgroundImage_ || image == colorSelectionOverlay_)
      continue;
    // Topmost first: whatever comes before the picture itself lies on it.
    const QList<QGraphicsItem *> stack =
        scene_->items(image->sceneBoundingRect());
    for (QGraphicsItem *other : stack) {
      if (other == image)
        break;
      QGraphicsItem *top = other->topLevelItem();
      if (top == eraserPreview_ || top == colorSelectionOverlay_ ||
          !other->isVisible() || other->type() == TransformHandleItem::Type ||
          other->type() == RasterLayerItem::Type ||
          other->type() == QGraphicsItemGroup::Type)
        continue;
      if (other->sceneTransform()
              .map(drawnShape(other))
              .intersects(image->sceneBoundingRect())) {
        backdrops.insert(image);
        break;
      }
    }
  }
  return backdrops;
}

void Canvas::eraseDab(const QPainterPath &ep,
                      const QSet<QGraphicsItem *> &protectedItems) {
  // Copy the list to avoid modifying the scene while iterating
  QList<QGraphicsItem *> itemsToCheck = scene_->items(ep);
  QList<QGraphicsItem *> itemsToRemove;
  for (QGraphicsItem *item : itemsToCheck) {
    if (!item || !item->isVisible())
      continue;
    // A group's shape() is its whole bounding box; test its children's real
    // shapes instead (they are in itemsToCheck too).
    if (item->type() == QGraphicsItemGroup::Type)
      continue;
    // Erase whole top-level items: removing a group child on its own would
    // detach it from the group and undo would restore it misplaced.
    QGraphicsItem *target = item->topLevelItem();
    if (target == eraserPreview_ || target == backgroundImage_ ||
        target == colorSelectionOverlay_)
      continue;
    if (target->type() == TransformHandleItem::Type)
      continue;
    // A raster layer's pixels are not an object: only the Pixel Eraser
    // removes them.
    if (target->type() == RasterLayerItem::Type)
      continue;
    if (itemsToRemove.contains(target) || protectedItems.contains(target) ||
        isItemLocked(target) || !target->isVisible())
      continue;
    bool hit = false;
    if (dynamic_cast<QGraphicsPixmapItem *>(item) ||
        dynamic_cast<BrushStrokeItem *>(item)) {
      // Raster objects: only their visible pixels count.
      hit = ep.intersects(item->sceneBoundingRect()) &&
            PixelEditAction::hitsOpaquePixels(item, ep);
    } else {
      // Only what is drawn counts: erasing inside an empty box must not
      // delete the box.
      hit = ep.intersects(item->sceneTransform().map(drawnShape(item)));
    }
    if (hit)
      itemsToRemove.append(target);
  }
  itemsToRemove = withConnectedWires(itemsToRemove);
  // Now safely remove items after iteration is complete
  for (QGraphicsItem *item : itemsToRemove) {
    if (!item)
      continue;
    std::unique_ptr<DeleteAction> action = prepareDeleteAction(item);
    if (action && eraserStrokeAction_) {
      eraserStrokeAction_->addAction(std::move(action));
    } else if (action) {
      addAction(std::move(action));
    }
    if (sceneController_) {
      sceneController_->removeItem(item, true);
    } else {
      scene_->removeItem(item);
      onItemRemoved(item);
    }
  }
}

// ---------------------------------------------------------------------------
// Pixel Eraser
// ---------------------------------------------------------------------------

void Canvas::beginPixelErase() {
  endPixelErase(); // a lost release must not merge two gestures
  pixelEraseActive_ = true;
  pixelEraseHasLast_ = false;
  pixelErasePrevDab_ = QPainterPath();
  pixelEraseHinted_ = false; // hint again if this stroke hits nothing
  clearTransformHandles();
}

void Canvas::pixelEraseAt(const QPointF &scenePos) {
  if (!pixelEraseActive_ || !scene_ || !layerManager_)
    return;
  Layer *layer = layerManager_->activeLayer();
  if (!layer || !layer->isVisible() || layer->isLocked()) {
    if (!pixelEraseHinted_) {
      pixelEraseHinted_ = true;
      emit statusMessage(tr("Pixel Eraser: the active layer is hidden or "
                            "locked."));
    }
    return;
  }
  // Erase along the whole segment since the last event, so fast drags
  // leave no gaps: one capsule for a hard edge (uniform strength), closely
  // spaced soft dabs otherwise.
  const qreal diameter = qMax<qreal>(1.0, eraserPen_.widthF());
  const QPointF from = pixelEraseHasLast_ ? pixelEraseLast_ : scenePos;
  pixelEraseLast_ = scenePos;
  pixelEraseHasLast_ = true;
  QList<QPainterPath> dabs;
  // Strength is "alpha removed per pass": every pixel the stroke crosses
  // must be erased about once, not once per overlapping mouse event.
  qreal dabStrength = pixelEraserStrength_;
  if (pixelEraserHardness_ >= 1.0) {
    QPainterPath capsule;
    capsule.addEllipse(scenePos, diameter / 2.0, diameter / 2.0);
    if (from != scenePos) {
      QPainterPath line(from);
      line.lineTo(scenePos);
      QPainterPathStroker stroker;
      stroker.setWidth(diameter);
      stroker.setCapStyle(Qt::RoundCap);
      capsule = capsule.united(stroker.createStroke(line));
    }
    // The previous event already erased its own capsule (which ends in the
    // circle this one starts from); erasing it again left darker beads.
    const QPainterPath fresh = pixelErasePrevDab_.isEmpty()
                                   ? capsule
                                   : capsule.subtracted(pixelErasePrevDab_);
    pixelErasePrevDab_ = capsule;
    if (fresh.isEmpty())
      return;
    dabs.append(fresh);
  } else {
    const qreal spacing = qMax<qreal>(1.0, diameter * 0.25);
    // About diameter / spacing dabs overlap each pixel on the stroke's
    // centre line; scale each dab so together they remove "strength".
    const qreal overlap = qMax<qreal>(1.0, diameter / spacing);
    dabStrength = 1.0 - std::pow(1.0 - pixelEraserStrength_, 1.0 / overlap);
    const qreal length = QLineF(from, scenePos).length();
    const int steps = qMax(1, qCeil(length / spacing));
    for (int i = (from == scenePos ? steps : 1); i <= steps; ++i) {
      QPainterPath dab;
      dab.addEllipse(from + (scenePos - from) * (qreal(i) / steps),
                     diameter / 2.0, diameter / 2.0);
      dabs.append(dab);
    }
  }
  QRectF dabRect;
  for (const QPainterPath &dab : dabs)
    dabRect = dabRect.united(dab.boundingRect());

  bool anyRaster = false;
  for (QGraphicsItem *item : layer->items()) {
    if (!item || !item->isVisible() ||
        (isItemLocked(item) && !dynamic_cast<QGraphicsPixmapItem *>(item)))
      continue;
    auto *raster = dynamic_cast<RasterLayerItem *>(item);
    const bool image = dynamic_cast<QGraphicsPixmapItem *>(item) ||
                       dynamic_cast<BrushStrokeItem *>(item);
    if (!raster && !image)
      continue; // vector objects are never touched by the Pixel Eraser
    anyRaster = true;
    if (!item->sceneBoundingRect().intersects(dabRect))
      continue;
    const ItemId id = itemStore() ? itemStore()->idForItem(item) : ItemId();
    if (!id.isValid())
      continue;
    bool invertible = false;
    const QTransform toItem = item->sceneTransform().inverted(&invertible);
    if (!invertible)
      continue;

    auto it = pixelEraseTargets_.find(id);
    if (raster) {
      if (it == pixelEraseTargets_.end()) {
        raster->surface().beginEdit();
        PixelEraseTarget target;
        target.tiled = true;
        pixelEraseTargets_.insert(id, target);
      }
      for (const QPainterPath &dab : dabs)
        raster->surface().erase(toItem.map(dab), dabStrength,
                                pixelEraserHardness_);
      raster->surfaceChanged();
      continue;
    }

    if (it == pixelEraseTargets_.end()) {
      PixelEraseTarget target;
      target.before = PixelEditAction::itemImage(item);
      target.working = target.before;
      it = pixelEraseTargets_.insert(id, target);
    }
    PixelEraseTarget &target = it.value();
    if (target.working.isNull())
      continue;
    QPointF offset;
    if (auto *pixmapItem = dynamic_cast<QGraphicsPixmapItem *>(item))
      offset = pixmapItem->offset();
    else if (auto *stroke = dynamic_cast<BrushStrokeItem *>(item))
      offset = stroke->imageRect().topLeft();
    const qreal dpr = target.working.devicePixelRatio();
    const QTransform toImage =
        toItem * QTransform::fromTranslate(-offset.x(), -offset.y()) *
        QTransform::fromScale(dpr, dpr);
    // A colour selection on this image limits erasing to its pixels.
    const bool masked = colorSelectionHasPixels_ &&
                        colorSelectionItemId_ == id &&
                        colorSelectionMask_.size() == target.working.size();
    const QImage preDab = masked ? target.working.copy() : QImage();
    QRectF touched;
    {
      QPainter p(&target.working);
      for (const QPainterPath &dab : dabs) {
        const QPainterPath local = toImage.map(dab);
        touched = touched.united(local.boundingRect());
        RasterSurface::erasePath(p, local, dabStrength, pixelEraserHardness_);
      }
    }
    if (masked) {
      const QRect area =
          touched.toAlignedRect().intersected(target.working.rect());
      for (int y = area.top(); y <= area.bottom(); ++y) {
        const uchar *maskRow = colorSelectionMask_.constScanLine(y);
        auto *row = reinterpret_cast<QRgb *>(target.working.scanLine(y));
        const auto *orig =
            reinterpret_cast<const QRgb *>(preDab.constScanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) {
          if (maskRow[x] == 0)
            row[x] = orig[x];
        }
      }
    }
    PixelEditAction::setItemImage(item, target.working);
  }
  if (!anyRaster && !pixelEraseHinted_) {
    pixelEraseHinted_ = true;
    emit statusMessage(
        tr("Pixel Eraser removes pixels from images, brush strokes and "
           "raster layers on the active layer. Use the Object Eraser (E) "
           "to delete vector objects."));
  }
}

void Canvas::endPixelErase(bool discard) {
  if (!pixelEraseActive_)
    return;
  pixelEraseActive_ = false;
  pixelEraseHasLast_ = false;
  auto composite = std::make_unique<CompositeAction>();
  for (auto it = pixelEraseTargets_.begin(); it != pixelEraseTargets_.end();
       ++it) {
    QGraphicsItem *item = itemStore() ? itemStore()->item(it.key()) : nullptr;
    if (it.value().tiled) {
      auto *raster = dynamic_cast<RasterLayerItem *>(item);
      if (!raster || !raster->surface().isRecording())
        continue;
      RasterTileDiff diff = raster->surface().endEdit();
      if (!diff.isEmpty())
        composite->addAction(std::make_unique<PixelEditAction>(
            it.key(), itemStore(), std::move(diff), tr("Pixel Erase")));
    } else if (it.value().before != it.value().working) {
      composite->addAction(std::make_unique<PixelEditAction>(
          it.key(), itemStore(), it.value().before, it.value().working,
          tr("Pixel Erase")));
    }
  }
  pixelEraseTargets_.clear();
  // The whole drag is one undo step.
  if (discard) {
    composite->undo();
  } else if (!composite->isEmpty()) {
    addAction(std::move(composite));
    emit canvasModified();
  }
}

// ---------------------------------------------------------------------------
// Painting on raster layers
// ---------------------------------------------------------------------------

bool Canvas::beginRasterStroke(const QPointF &scenePos, const QPen &pen) {
  endRasterStroke();
  if (!layerManager_ || !itemStore())
    return false;
  Layer *layer = layerManager_->activeLayer();
  if (!layer || layer->type() != Layer::Type::Raster)
    return false;
  if (!layer->isVisible() || layer->isLocked()) {
    emit statusMessage(tr("The active raster layer is hidden or locked."));
    return true; // consumed: never draw vector strokes on it instead
  }
  RasterLayerItem *raster = nullptr;
  for (QGraphicsItem *item : layer->items()) {
    raster = dynamic_cast<RasterLayerItem *>(item);
    if (raster)
      break;
  }
  rasterStrokeCreated_ = false;
  if (!raster) {
    raster = new RasterLayerItem();
    raster->setZValue(0);
    const ItemId id = itemStore()->registerItem(raster);
    layer->addItem(id, itemStore());
    layerManager_->updateLayerZOrder();
    rasterStrokeCreated_ = true;
  }
  rasterStrokeItemId_ = itemStore()->idForItem(raster);
  rasterStrokeActive_ = true;
  rasterStrokeLast_ = raster->mapFromScene(scenePos);
  rasterStrokePen_ = pen;
  raster->surface().beginEdit();
  raster->paintStroke(rasterStrokeLast_, rasterStrokeLast_, rasterStrokePen_);
  return true;
}

void Canvas::continueRasterStroke(const QPointF &scenePos) {
  if (!rasterStrokeActive_ || !itemStore())
    return;
  auto *raster =
      dynamic_cast<RasterLayerItem *>(itemStore()->item(rasterStrokeItemId_));
  if (!raster)
    return;
  const QPointF local = raster->mapFromScene(scenePos);
  raster->paintStroke(rasterStrokeLast_, local, rasterStrokePen_);
  rasterStrokeLast_ = local;
}

void Canvas::endRasterStroke(bool discard) {
  if (!rasterStrokeActive_)
    return;
  rasterStrokeActive_ = false;
  auto *raster = itemStore() ? dynamic_cast<RasterLayerItem *>(
                                   itemStore()->item(rasterStrokeItemId_))
                             : nullptr;
  if (!raster || !raster->surface().isRecording())
    return;
  RasterTileDiff diff = raster->surface().endEdit();
  if (discard) {
    if (rasterStrokeCreated_ && sceneController_)
      sceneController_->removeItem(raster, false);
    else if (!diff.isEmpty())
      PixelEditAction(rasterStrokeItemId_, itemStore(), std::move(diff),
                      tr("Paint"))
          .undo();
    return;
  }
  if (diff.isEmpty() && !rasterStrokeCreated_)
    return;
  auto composite = std::make_unique<CompositeAction>();
  if (rasterStrokeCreated_) {
    if (std::unique_ptr<DrawAction> draw = prepareDrawAction(raster))
      composite->addAction(std::move(draw));
  }
  if (!diff.isEmpty())
    composite->addAction(std::make_unique<PixelEditAction>(
        rasterStrokeItemId_, itemStore(), std::move(diff), tr("Paint")));
  addAction(std::move(composite));
  emit canvasModified();
}

void Canvas::dragEnterEvent(QDragEnterEvent *event) {
  // Accept the drag if it contains URLs (files) or a library element
  if (event->mimeData()->hasUrls() ||
      event->mimeData()->hasFormat(kElementMimeType)) {
    dragAccepted_ = true;
    event->acceptProposedAction();
    return;
  }
  dragAccepted_ = false;
  QGraphicsView::dragEnterEvent(event);
}

void Canvas::dragMoveEvent(QDragMoveEvent *event) {
  // Accept the drag move if it contains URLs (files)
  if (dragAccepted_ && (event->mimeData()->hasUrls() ||
                        event->mimeData()->hasFormat(kElementMimeType))) {
    event->acceptProposedAction();
    return;
  }
  QGraphicsView::dragMoveEvent(event);
}

void Canvas::dragLeaveEvent(QDragLeaveEvent *event) {
  if (dragAccepted_) {
    dragAccepted_ = false;
    event->accept();
    return;
  }
  QGraphicsView::dragLeaveEvent(event);
}

void Canvas::dropEvent(QDropEvent *event) {
  // Handle the dropped files
  const QMimeData *mimeData = event->mimeData();

  if (mimeData->hasFormat(kElementMimeType)) {
    dragAccepted_ = false;
    placeElementAt(QString::fromUtf8(mimeData->data(kElementMimeType)),
                   mapToScene(event->position().toPoint()));
    event->acceptProposedAction();
    return;
  }

  if (mimeData->hasUrls()) {
    dragAccepted_ = false;
    QList<QUrl> urls = mimeData->urls();

    // Process each dropped file
    for (const QUrl &url : urls) {
      if (url.isLocalFile()) {
        QString filePath = url.toLocalFile();

        // Extract file extension using QFileInfo for robust handling
        QString extension = QFileInfo(filePath).suffix().toLower();

        if (extension == "fspd") {
          // Deferred: the "save changes?" question must not be asked while
          // the drag source is still waiting for the drop to return.
          QTimer::singleShot(0, this,
                             [this, filePath]() { loadProjectFile(filePath); });
          event->acceptProposedAction();
          return;
        }

        // Check if the file is a PDF - emit signal to open in PDF viewer
        if (extension == "pdf") {
          emit pdfFileDropped(filePath);
          event->acceptProposedAction();
          return;
        }

#ifdef HAVE_QT_SVG
        // Check if the file is an SVG
        if (extension == "svg") {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
          QPointF dropPosition = mapToScene(event->position().toPoint());
#else
          QPointF dropPosition = mapToScene(event->pos());
#endif
          importSvg(filePath, dropPosition);
        } else
#endif
          // Check if the file is a supported image format
          if (SUPPORTED_IMAGE_EXTENSIONS.contains(extension)) {
            // Get the drop position in scene coordinates
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            QPointF dropPosition = mapToScene(event->position().toPoint());
#else
          QPointF dropPosition = mapToScene(event->pos());
#endif

            // Load the dropped image
            loadDroppedImage(filePath, dropPosition);
          } else {
            // Inform user about unsupported file type
            QMessageBox::warning(
                this, "Unsupported File",
                QString(
                    "File '%1' is not a supported format.\n\nSupported "
#ifdef HAVE_QT_SVG
                    "formats: PNG, JPG, JPEG, BMP, GIF, WebP, TIFF, SVG, PDF")
#else
                  "formats: PNG, JPG, JPEG, BMP, GIF, WebP, TIFF, PDF")
#endif
                    .arg(QFileInfo(filePath).fileName()));
          }
      }
    }

    event->acceptProposedAction();
    return;
  }

  QGraphicsView::dropEvent(event);
}

void Canvas::loadDroppedImage(const QString &filePath,
                              const QPointF &dropPosition) {
  QImageReader reader(filePath);
  reader.setAutoTransform(true);
  const QImage image = reader.read();
  if (image.isNull()) {
    QMessageBox::warning(this, "Invalid Image",
                         QString("Failed to load image from '%1'.\n\nThe file "
                                 "may be corrupted or not a valid image.")
                             .arg(QFileInfo(filePath).fileName()));
    return;
  }
  insertImage(image, dropPosition, QFileInfo(filePath).fileName());
}

void Canvas::addImageFromScreenshot(const QImage &image) {
  insertImage(image, mapToScene(viewport()->rect().center()));
}

void Canvas::contextMenuEvent(QContextMenuEvent *event) {
  if (!scene_) {
    QGraphicsView::contextMenuEvent(event);
    return;
  }

  // A right click during a drag would open the menu over a half-made edit.
  if (hasDragInProgress()) {
    event->accept();
    return;
  }

  // The menu must act on what was right-clicked, not on an earlier selection.
  if (event->reason() == QContextMenuEvent::Mouse &&
      (currentShape_ == Selection || currentShape_ == LassoSelection)) {
    if (QGraphicsItem *hit = selectableCanvasItemAtViewportPos(event->pos())) {
      if (!hit->isSelected()) {
        scene_->clearSelection();
        hit->setSelected(true);
      }
    } else {
      const QPointF pos = mapToScene(event->pos());
      const QList<QGraphicsItem *> selected = scene_->selectedItems();
      if (std::none_of(selected.cbegin(), selected.cend(),
                       [&pos](QGraphicsItem *item) {
                         return item->sceneBoundingRect().contains(pos);
                       }))
        scene_->clearSelection();
    }
  }

  QMenu contextMenu(this);

  // Clipboard actions - always available
  auto md = QApplication::clipboard()->mimeData();
  bool canPaste = md && (md->hasFormat(kCanvasItemsMime) || md->hasImage() ||
                         md->hasUrls() || md->hasText());

  QAction *pasteAction = contextMenu.addAction("Paste");
  pasteAction->setShortcut(QKeySequence::Paste);
  pasteAction->setEnabled(canPaste);
  // Where the menu was opened, not where its "Paste" entry happens to be.
  const QPointF menuPos = mapToScene(event->pos());
  connect(pasteAction, &QAction::triggered, this,
          [this, menuPos]() { pasteAt(menuPos); });
  contextMenu.addAction(tr("Insert Image..."), this, &Canvas::insertImageFile);
  contextMenu.addAction(tr("Copy as Image"), this, &Canvas::copyAsImage);
  // A locked object cannot be selected, so offer to unlock it from here.
  const QList<QGraphicsItem *> under = items(event->pos());
  for (QGraphicsItem *item : under) {
    QGraphicsItem *top = item->topLevelItem();
    const ItemId id = itemStore() ? itemStore()->idForItem(top) : ItemId();
    if (!id.isValid() || top->data(0).toString() != QLatin1String("locked"))
      continue;
    contextMenu.addAction(tr("Unlock This Object"), this,
                          [this, id]() { recordLockChange({id}, false); });
    break;
  }
  QAction *selectAllAction = contextMenu.addAction("Select All");
  selectAllAction->setShortcut(QKeySequence::SelectAll);
  selectAllAction->setEnabled(isSelectionTool());
  connect(selectAllAction, &QAction::triggered, this, &Canvas::selectAll);

  // Selection-specific actions
  if (!scene_->selectedItems().isEmpty()) {
    contextMenu.addSeparator();

    QAction *copyAction = contextMenu.addAction("Copy");
    copyAction->setShortcut(QKeySequence::Copy);
    connect(copyAction, &QAction::triggered, this, &Canvas::copySelectedItems);

    QAction *cutAction = contextMenu.addAction("Cut");
    cutAction->setShortcut(QKeySequence::Cut);
    connect(cutAction, &QAction::triggered, this, &Canvas::cutSelectedItems);

    QAction *deleteAction = contextMenu.addAction("Delete");
    deleteAction->setShortcut(QKeySequence::Delete);
    connect(deleteAction, &QAction::triggered, this,
            &Canvas::deleteSelectedItems);

    QAction *duplicateAction = contextMenu.addAction("Duplicate");
    duplicateAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    connect(duplicateAction, &QAction::triggered, this,
            &Canvas::duplicateSelectedItems);

    contextMenu.addAction(tr("Lock in Place"), this,
                          &Canvas::lockSelectedItems);

    const QList<QGraphicsItem *> menuSelection = scene_->selectedItems();
    QAction *groupAction = contextMenu.addAction("Group");
    groupAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    groupAction->setEnabled(menuSelection.size() > 1);
    connect(groupAction, &QAction::triggered, this,
            &Canvas::groupSelectedItems);
    QAction *ungroupAction = contextMenu.addAction("Ungroup");
    ungroupAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_U));
    ungroupAction->setEnabled(std::any_of(
        menuSelection.cbegin(), menuSelection.cend(), [](QGraphicsItem *item) {
          return item->type() == QGraphicsItemGroup::Type &&
                 !Attachments::asConnector(item).head;
        }));
    connect(ungroupAction, &QAction::triggered, this,
            &Canvas::ungroupSelectedItems);

    contextMenu.addSeparator();

    // Arrange submenu for z-order control
    QMenu *arrangeMenu = contextMenu.addMenu("Arrange");

    QAction *bringToFrontAction = arrangeMenu->addAction("Bring to Front");
    bringToFrontAction->setShortcut(
        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketRight));
    connect(bringToFrontAction, &QAction::triggered, this,
            &Canvas::bringToFront);

    QAction *bringForwardAction = arrangeMenu->addAction("Bring Forward");
    bringForwardAction->setShortcut(
        QKeySequence(Qt::CTRL | Qt::Key_BracketRight));
    connect(bringForwardAction, &QAction::triggered, this,
            &Canvas::bringForward);

    QAction *sendBackwardAction = arrangeMenu->addAction("Send Backward");
    sendBackwardAction->setShortcut(
        QKeySequence(Qt::CTRL | Qt::Key_BracketLeft));
    connect(sendBackwardAction, &QAction::triggered, this,
            &Canvas::sendBackward);

    QAction *sendToBackAction = arrangeMenu->addAction("Send to Back");
    sendToBackAction->setShortcut(
        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft));
    connect(sendToBackAction, &QAction::triggered, this, &Canvas::sendToBack);

    contextMenu.addSeparator();

    QMenu *exportMenu = contextMenu.addMenu("Export Selection");
    QAction *exportSVGAction = exportMenu->addAction("As SVG...");
    QAction *exportPNGAction = exportMenu->addAction("As PNG...");
    QAction *exportJPGAction = exportMenu->addAction("As JPG...");
    QAction *exportWebPAction = exportMenu->addAction("As WebP...");
    QAction *exportTIFFAction = exportMenu->addAction("As TIFF...");

#ifdef HAVE_QT_SVG
    connect(exportSVGAction, &QAction::triggered, this,
            &Canvas::exportSelectionToSVG);
#else
    exportSVGAction->setEnabled(false);
    exportSVGAction->setText("As SVG (requires Qt SVG)");
#endif
    connect(exportPNGAction, &QAction::triggered, this,
            &Canvas::exportSelectionToPNG);
    connect(exportJPGAction, &QAction::triggered, this,
            &Canvas::exportSelectionToJPG);
    connect(exportWebPAction, &QAction::triggered, this,
            &Canvas::exportSelectionToWebP);
    connect(exportTIFFAction, &QAction::triggered, this,
            &Canvas::exportSelectionToTIFF);

    QAction *exportSingleAction =
        exportMenu->addAction("One Element (Lossless)...");
    connect(exportSingleAction, &QAction::triggered, this,
            &Canvas::exportSingleElementToPNG);

    contextMenu.addSeparator();

    QAction *perspectiveAction =
        contextMenu.addAction("Perspective Transform...");
    connect(perspectiveAction, &QAction::triggered, this,
            &Canvas::perspectiveTransformSelectedItems);

    QAction *rotateAction = contextMenu.addAction("Rotate...");
    connect(rotateAction, &QAction::triggered, this,
            &Canvas::rotateSelectedItems);

    QAction *alignAction = contextMenu.addAction("Align Items...");
    connect(alignAction, &QAction::triggered, this,
            &Canvas::alignSelectedItems);

    QAction *changeColorAction = contextMenu.addAction("Change Color...");
    connect(changeColorAction, &QAction::triggered, this,
            &Canvas::changeColorOfSelectedItems);
  }

  if (hasActiveColorSelection()) {
    contextMenu.addSeparator();
    QAction *extractAction =
        contextMenu.addAction("Extract Color Selection to New Layer");
    connect(extractAction, &QAction::triggered, this,
            &Canvas::extractColorSelectionToNewLayer);

    QAction *clearSelectionAction =
        contextMenu.addAction("Clear Color Selection");
    connect(clearSelectionAction, &QAction::triggered, this,
            &Canvas::clearColorSelection);
  }

  contextMenu.exec(event->globalPos());
}

void Canvas::exportSelectionToSVG() {
  finishInlineEditing(); // include text still being typed
#ifndef HAVE_QT_SVG
  QMessageBox::information(this, "SVG Export Unavailable",
                           "SVG export requires the Qt SVG module, which was "
                           "not found at build time.");
  return;
#else
  const QList<QGraphicsItem *> items = exportableSelection();
  if (items.isEmpty())
    return;

  QString fileName =
      FileDialogs::getSave(this, "Export Selection as SVG", "", "SVG (*.svg)");
  if (fileName.isEmpty())
    return;
  if (!fileName.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive))
    fileName = withSuffixConfirmed(this, fileName, fileName + ".svg");
  if (fileName.isEmpty())
    return;

  showBusySpinner(tr("Exporting SVG…"));
  // Selections export on a transparent background.
  DocumentExporter exporter(layerManager_, nullptr, Qt::transparent);
  exporter.setItems(items);
  const ExportResult result =
      exporter.exportToFile(fileName, ExportFormat::Svg);
  hideBusySpinner();
  reportExportResult(fileName, result);
#endif
}

QList<QGraphicsItem *> Canvas::documentItems() const {
  // Everything that belongs to the drawing (visible layers' items plus an
  // opened base image) - never tool overlays, previews or handles.
  QList<QGraphicsItem *> items;
  if (backgroundImage_ && backgroundImage_->isVisible())
    items.append(backgroundImage_);
  if (layerManager_) {
    for (int i = 0; i < layerManager_->layerCount(); ++i) {
      Layer *layer = layerManager_->layer(i);
      if (!layer || !layer->isVisible())
        continue;
      const QList<QGraphicsItem *> layerItems = layer->items();
      for (QGraphicsItem *item : layerItems) {
        if (item && item->isVisible())
          items.append(item);
      }
    }
  }
  return items;
}

QRectF Canvas::documentExportRect(const QList<QGraphicsItem *> &items) const {
  QRectF bounds = visibleBounds(items);
  if (bounds.isEmpty())
    bounds = scene_ ? scene_->sceneRect() : QRectF(0, 0, 1, 1);
  return bounds.adjusted(-10, -10, 10, 10);
}

QList<QGraphicsItem *> Canvas::exportableSelection() const {
  QList<QGraphicsItem *> items;
  if (!scene_)
    return items;
  for (QGraphicsItem *item : scene_->selectedItems()) {
    if (item && !item->parentItem() && item != eraserPreview_ &&
        item != backgroundImage_ && item != colorSelectionOverlay_ &&
        item->type() != TransformHandleItem::Type)
      items.append(item);
  }
  return withLabels(items);
}

QRectF Canvas::visibleBounds(const QList<QGraphicsItem *> &items) {
  QRectF bounds;
  for (QGraphicsItem *item : items) {
    if (item && item->isVisible())
      bounds = bounds.isNull() ? item->sceneBoundingRect()
                               : bounds.united(item->sceneBoundingRect());
  }
  return bounds;
}

void Canvas::renderItems(QPainter *painter, const QRectF &target,
                         const QRectF &source,
                         const QList<QGraphicsItem *> &items) {
  if (!scene_ || !painter)
    return;
  // Render through the scene (children, stacking order and opacity all
  // correct) with everything else - overlays, previews, handles, other
  // items - hidden and without selection outlines.
  const QList<QGraphicsItem *> selection = scene_->selectedItems();
  scene_->clearSelection();
  const QSet<QGraphicsItem *> keep(items.cbegin(), items.cend());
  QList<QGraphicsItem *> hidden;
  for (QGraphicsItem *item : scene_->items()) {
    if (item->parentItem() || keep.contains(item) || !item->isVisible())
      continue;
    item->setVisible(false);
    hidden.append(item);
  }
  // The target is pre-filled by the caller (canvas colour, white for JPEG,
  // transparent for selections); the scene's own background brush would
  // otherwise paint over transparent exports.
  const QBrush sceneBackground = scene_->backgroundBrush();
  scene_->setBackgroundBrush(Qt::NoBrush);
  scene_->render(painter, target, source);
  scene_->setBackgroundBrush(sceneBackground);
  for (QGraphicsItem *item : hidden)
    item->setVisible(true);
  for (QGraphicsItem *item : selection)
    item->setSelected(true);
}

QImage Canvas::renderItemsToImage(const QList<QGraphicsItem *> &items,
                                  const QRectF &source, QImage::Format format,
                                  const QColor &fill) {
  QImage image(source.size().toSize(), format);
  image.fill(fill);
  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setRenderHint(QPainter::TextAntialiasing);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  renderItems(&painter, QRectF(QPointF(), QSizeF(image.size())), source, items);
  return image;
}

void Canvas::exportSelectionImage(const QString &title, const QString &filter,
                                  const char *format,
                                  QImage::Format imageFormat,
                                  const QColor &fill) {
  finishInlineEditing(); // include text still being typed
  const QList<QGraphicsItem *> items = exportableSelection();
  if (items.isEmpty())
    return;
  QString fileName = FileDialogs::getSave(this, title, "", filter);
  if (fileName.isEmpty())
    return;
  Q_UNUSED(imageFormat);
  // The dialog's filter decides the format when no extension was typed.
  if (DocumentExporter::formatForFileName(fileName) == ExportFormat::Unknown)
    fileName = withSuffixConfirmed(this, fileName,
                                   fileName + QLatin1Char('.') +
                                       QString::fromLatin1(format).toLower());
  if (fileName.isEmpty())
    return;
  showBusySpinner(tr("Exporting…"));
  DocumentExporter exporter(layerManager_, nullptr, fill);
  exporter.setItems(items);
  const ExportResult result = exporter.exportToFile(fileName);
  hideBusySpinner();
  reportExportResult(fileName, result);
}

void Canvas::exportSelectionToPNG() {
  exportSelectionImage("Export Selection as PNG", "PNG (*.png)", "PNG",
                       QImage::Format_ARGB32, Qt::transparent);
}

void Canvas::exportSelectionToJPG() {
  // JPEG has no alpha: use the drawing's background (content colours such as
  // schematic symbols follow it; white-on-white would vanish).
  exportSelectionImage("Export Selection as JPG", "JPEG (*.jpg)", "JPG",
                       QImage::Format_RGB32, backgroundColor_);
}

void Canvas::exportSelectionToWebP() {
  exportSelectionImage("Export Selection as WebP", "WebP (*.webp)", "WEBP",
                       QImage::Format_ARGB32, Qt::transparent);
}

void Canvas::exportSelectionToTIFF() {
  exportSelectionImage("Export Selection as TIFF", "TIFF (*.tiff *.tif)",
                       "TIFF", QImage::Format_ARGB32, Qt::transparent);
}

bool Canvas::importSvg(const QString &filePath, const QPointF &position) {
  if (!activeLayerAcceptsNewItems())
    return false;
#ifndef HAVE_QT_SVG
  Q_UNUSED(filePath)
  Q_UNUSED(position)
  QMessageBox::information(this, "SVG Import Unavailable",
                           "SVG import requires the Qt SVG module, which was "
                           "not found at build time.");
  return false;
#else
  QSvgRenderer renderer(filePath);
  if (!renderer.isValid()) {
    QMessageBox::warning(
        this, "Invalid SVG",
        QString("Failed to load SVG from '%1'.\n\nThe file may be corrupted or "
                "not a valid SVG.")
            .arg(QFileInfo(filePath).fileName()));
    return false;
  }

  QSize svgSize = renderer.defaultSize();
  if (svgSize.isEmpty())
    svgSize = QSize(400, 400);

  QImage image(svgSize, QImage::Format_ARGB32);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  renderer.render(&painter);
  painter.end();

  QPixmap pixmap = QPixmap::fromImage(image);
  QGraphicsPixmapItem *pixmapItem = new QGraphicsPixmapItem(pixmap);

  pixmapItem->setPos(position.x() - svgSize.width() / 2.0,
                     position.y() - svgSize.height() / 2.0);
  pixmapItem->setFlag(QGraphicsItem::ItemIsSelectable, true);
  pixmapItem->setFlag(QGraphicsItem::ItemIsMovable, true);

  if (sceneController_) {
    sceneController_->addItem(pixmapItem);
  } else {
    scene_->addItem(pixmapItem);
  }
  addDrawAction(pixmapItem);
  return true;
#endif
}

void Canvas::updateTransformHandles() {
  // Remember the order objects were selected in: the first one is the
  // reference for alignment (Qt's selectedItems() has no defined order).
  if (scene_ && itemStore()) {
    QList<ItemId> nowSelected;
    for (QGraphicsItem *item : scene_->selectedItems()) {
      const ItemId id = itemStore()->idForItem(item);
      if (id.isValid())
        nowSelected.append(id);
    }
    // Hash lookups: with thousands selected the list scans were quadratic.
    const QSet<ItemId> nowSelectedSet(nowSelected.cbegin(), nowSelected.cend());
    selectionOrder_.erase(std::remove_if(selectionOrder_.begin(),
                                         selectionOrder_.end(),
                                         [&](const ItemId &id) {
                                           return !nowSelectedSet.contains(id);
                                         }),
                          selectionOrder_.end());
    QSet<ItemId> alreadyOrdered(selectionOrder_.cbegin(),
                                selectionOrder_.cend());
    for (const ItemId &id : nowSelected)
      if (!alreadyOrdered.contains(id)) {
        selectionOrder_.append(id);
        alreadyOrdered.insert(id);
      }
  }
  // Only show transform handles when in selection mode
  if (currentShape_ != Selection) {
    clearTransformHandles();
    return;
  }

  if (!scene_)
    return;
  ItemStore *store = itemStore();
  QList<QGraphicsItem *> selectedItems = scene_->selectedItems();
  // A lone line or arrow is edited by its ends, not by a box around it.
  if (QGraphicsItem *connector = soleConnector())
    selectedItems.removeAll(connector);
  viewport()->update();

  // Several objects get one box around them all.
  selectedItems.removeIf([this](QGraphicsItem *item) {
    return !item || item->parentItem() ||
           item->type() == TransformHandleItem::Type ||
           item->type() == WireItem::Type || item == eraserPreview_ ||
           item == backgroundImage_ || item == colorSelectionOverlay_;
  });
  const bool together = selectedItems.size() > 1;
  TransformHandleItem *box = selectionBox();
  if (box && !together) {
    transformHandles_.removeAll(box);
    scene_->removeItem(box);
    delete box;
    box = nullptr;
  }
  if (together)
    selectedItems.clear(); // no handles of their own

  // Build a set of selected ItemIds for O(1) lookup.
  QSet<ItemId> selectedIds;
  if (store) {
    selectedIds.reserve(selectedItems.size());
    for (QGraphicsItem *item : selectedItems) {
      if (!item)
        continue;
      ItemId id = store->idForItem(item);
      if (id.isValid())
        selectedIds.insert(id);
    }
  }

  // Build a map of existing handles for O(1) lookup.
  QHash<ItemId, TransformHandleItem *> handleMap;
  handleMap.reserve(transformHandles_.size());

  // Remove handles for items that are no longer selected
  QMutableListIterator<TransformHandleItem *> it(transformHandles_);
  while (it.hasNext()) {
    TransformHandleItem *handle = it.next();
    if (!handle) {
      it.remove();
      continue;
    }
    if (handle->isForSelection()) {
      handle->updateHandles();
      continue;
    }
    const ItemId hid = handle->targetItemId();
    bool stillSelected = hid.isValid()
                             ? selectedIds.contains(hid)
                             : selectedItems.contains(handle->targetItem());
    if (!stillSelected) {
      if (scene_)
        scene_->removeItem(handle);
      delete handle;
      it.remove();
    } else {
      // Retained handles still need a refresh: their geometry depends on
      // the target bounds and on the current view scale.
      handle->updateHandles();
      if (hid.isValid())
        handleMap.insert(hid, handle);
    }
  }

  // Add handles for newly selected items
  for (QGraphicsItem *item : selectedItems) {
    if (!item)
      continue;
    // Skip non-transformable items
    if (item == eraserPreview_ || item == backgroundImage_ ||
        item == colorSelectionOverlay_)
      continue;

    // Skip TransformHandleItems themselves (check by type), and anything
    // that is a part of another object
    if (item->type() == TransformHandleItem::Type || item->parentItem())
      continue;

    // Skip wires – they have no meaningful resize/rotate handles
    // (transforms are applied to connected elements instead).
    if (item->type() == WireItem::Type)
      continue;

    // Check if handle already exists for this item (O(1) lookup)
    ItemId id;
    if (store) {
      id = store->idForItem(item);
    }
    if (id.isValid() && handleMap.contains(id))
      continue;

    if (!store) {
      qWarning() << "Cannot create TransformHandleItem without ItemStore";
      continue;
    }
    if (!id.isValid()) {
      id = registerItem(item);
    }
    if (!id.isValid())
      continue;

    addTransformHandle(id);
  }
  if (together && !box && store) {
    addTransformHandle(ItemId()); // stands for the whole selection
    if (TransformHandleItem *added = selectionBox())
      added->updateHandles();
  }
}

TransformHandleItem *Canvas::selectionBox() const {
  for (TransformHandleItem *handle : transformHandles_)
    if (handle && handle->isForSelection())
      return handle;
  return nullptr;
}

void Canvas::addTransformHandle(const ItemId &id) {
  auto *handle = new TransformHandleItem(id, itemStore(), this);
  scene_->addItem(handle);
  transformHandles_.append(handle);

  // Connect to save pre-transform state when transform starts
  connect(handle, &TransformHandleItem::transformStarted, this,
          [this]() { savePreTransformStates(); });

  // Connect to create undo actions and update handles when transform
  // completes
  connect(handle, &TransformHandleItem::transformCompleted, this,
          [this, handle]() {
            createTransformUndoActions();
            if (handle)
              handle->updateHandles();
            emit canvasModified();
          });

  // Connect to apply resize/rotation to other selected items
  connect(handle, &TransformHandleItem::resizeRestarted, this,
          [this]() { restorePreTransformStates(); });
  connect(handle, &TransformHandleItem::resizeApplied, this,
          [this, handle](qreal scaleX, qreal scaleY, const QPointF &anchor) {
            applyResizeToOtherItems(handle->targetItem(), scaleX, scaleY,
                                    anchor);
          });
  connect(handle, &TransformHandleItem::rotationApplied, this,
          [this, handle](qreal angleDelta, const QPointF &center) {
            applyRotationToOtherItems(handle->targetItem(), angleDelta, center);
          });
}

void Canvas::clearTransformHandles() {
  for (TransformHandleItem *handle : transformHandles_) {
    if (handle) {
      // Deletion restores target flags (e.g. ItemIsMovable) via destructor,
      // so delete BEFORE clearing the target reference.
      if (scene_)
        scene_->removeItem(handle);
      delete handle;
    }
  }
  transformHandles_.clear();
}

void Canvas::applyResizeToOtherItems(QGraphicsItem *sourceItem, qreal scaleX,
                                     qreal scaleY, const QPointF &anchor) {
  if (!scene_)
    return;

  QList<QGraphicsItem *> selectedItems = scene_->selectedItems();
  for (QGraphicsItem *item : selectedItems) {
    if (!item || item == sourceItem || followingLabels_.contains(item))
      continue;
    if (item == eraserPreview_ || item == backgroundImage_ ||
        item == colorSelectionOverlay_)
      continue;
    // Wires are re-routed from their pins (path in scene coordinates);
    // transforming them as well would warp them away from the pins.
    if (item->type() == TransformHandleItem::Type ||
        item->type() == WireItem::Type)
      continue;

    // Handle text items specially - adjust font size instead of transform
    // scaling, then reposition relative to the shared anchor.
    if (LatexTextItem *textItem = dynamic_cast<LatexTextItem *>(item)) {
      // Prefer the axis that actually changed; use average for corner drags.
      qreal dx = qAbs(scaleX - 1.0);
      qreal dy = qAbs(scaleY - 1.0);
      qreal uniformScale = 1.0;
      if (dx > 0.0001 && dy > 0.0001) {
        uniformScale = (scaleX + scaleY) / 2.0;
      } else if (dx > 0.0001) {
        uniformScale = scaleX;
      } else if (dy > 0.0001) {
        uniformScale = scaleY;
      }

      QFont currentFont = textItem->font();
      qreal currentSize = currentFont.pointSizeF();
      if (currentSize <= 0.0) {
        currentSize = static_cast<qreal>(currentFont.pointSize());
      }
      if (currentSize <= 0.0) {
        currentSize = 14.0;
      }

      qreal newSize = qBound(8.0, currentSize * uniformScale, 256.0);
      if (qAbs(newSize - currentSize) > 0.01) {
        currentFont.setPointSizeF(newSize);
        textItem->setFont(currentFont);
      }

      // Reposition so the text's center moves relative to the shared anchor
      // just like every other item, preserving relative layout.
      QRectF bounds =
          textItem->mapToScene(textItem->boundingRect()).boundingRect();
      QPointF center = bounds.center();
      QPointF newCenter = anchor + QPointF((center.x() - anchor.x()) * scaleX,
                                           (center.y() - anchor.y()) * scaleY);
      QPointF localCenter = textItem->mapFromScene(center);
      QPointF newSceneCenter = textItem->mapToScene(localCenter);
      textItem->setPos(textItem->pos() + (newCenter - newSceneCenter));
      continue;
    }

    // Scale around the shared anchor point so relative positions are preserved
    TransformHandleItem::scaleInScene(item, scaleX, scaleY, anchor);
  }

  // Update all transform handles
  for (TransformHandleItem *handle : transformHandles_) {
    if (handle)
      handle->updateHandles();
  }
}

void Canvas::applyRotationToOtherItems(QGraphicsItem *sourceItem,
                                       qreal angleDelta,
                                       const QPointF &center) {
  if (!scene_)
    return;

  QList<QGraphicsItem *> selectedItems = scene_->selectedItems();
  for (QGraphicsItem *item : selectedItems) {
    if (!item || item == sourceItem || followingLabels_.contains(item))
      continue;
    if (item == eraserPreview_ || item == backgroundImage_ ||
        item == colorSelectionOverlay_)
      continue;
    // Wires are re-routed from their pins (path in scene coordinates);
    // transforming them as well would warp them away from the pins.
    if (item->type() == TransformHandleItem::Type ||
        item->type() == WireItem::Type)
      continue;

    // Rotate around the shared center so relative positions are preserved
    QPointF localCenter = item->mapFromScene(center);

    QTransform rotateTransform;
    rotateTransform.translate(localCenter.x(), localCenter.y());
    rotateTransform.rotate(angleDelta);
    rotateTransform.translate(-localCenter.x(), -localCenter.y());

    item->setTransform(item->transform() * rotateTransform);

    // Keep the shared center fixed in scene space
    QPointF newCenterPos = item->mapToScene(localCenter);
    QPointF posAdjust = center - newCenterPos;
    item->setPos(item->pos() + posAdjust);
  }

  // Update all transform handles
  for (TransformHandleItem *handle : transformHandles_) {
    if (handle)
      handle->updateHandles();
  }
}

void Canvas::savePreTransformStates() {
  preTransformStates_.clear();
  if (!scene_)
    return;

  ItemStore *store = itemStore();
  if (!store)
    return;

  QList<QGraphicsItem *> selectedItems = scene_->selectedItems();
  for (QGraphicsItem *item : selectedItems) {
    if (!item)
      continue;
    if (item == eraserPreview_ || item == backgroundImage_ ||
        item == colorSelectionOverlay_)
      continue;
    // Wires are re-routed from their pins (path in scene coordinates);
    // transforming them as well would warp them away from the pins.
    if (item->type() == TransformHandleItem::Type ||
        item->type() == WireItem::Type)
      continue;

    ItemId id = store->idForItem(item);
    if (!id.isValid())
      continue;

    ItemPreTransformState state;
    state.id = id;
    state.transform = item->transform();
    state.pos = item->pos();
    state.geometry = TransformHandleItem::geometryOf(item);

    // Only LatexTextItem is handled here because it is the only text type
    // whose resize changes font size instead of applying a scale transform.
    if (auto *textItem = dynamic_cast<LatexTextItem *>(item)) {
      state.isTextItem = true;
      state.font = textItem->font();
    }

    preTransformStates_.append(state);
  }
  // A selected label of a selected shape or line is not stretched or turned
  // by itself: it goes where its object goes, as when that is alone.
  followingLabels_.clear();
  const QList<QGraphicsItem *> all = documentItems();
  for (QGraphicsItem *item : std::as_const(selectedItems)) {
    QGraphicsItem *label = Attachments::labelFor(item, all);
    if (label && label->isSelected())
      followingLabels_.insert(label);
  }
  QList<QGraphicsItem *> moving;
  for (const ItemPreTransformState &state : preTransformStates_)
    if (QGraphicsItem *item = store->item(state.id);
        !followingLabels_.contains(item))
      moving.append(item);
  beginAttachments(moving);
}

void Canvas::createTransformUndoActions() {
  if (preTransformStates_.isEmpty())
    return;

  ItemStore *store = itemStore();
  if (!store)
    return;

  auto composite = std::make_unique<CompositeAction>();

  for (const ItemPreTransformState &state : preTransformStates_) {
    QGraphicsItem *item = store->item(state.id);
    if (!item)
      continue;

    // A resize changes either the geometry or the transform. A line's
    // geometry is read in page coordinates, so turning it changes that too,
    // and redoing it as well as the turn would turn it twice.
    const QVariant geometry = TransformHandleItem::geometryOf(item);
    if (state.geometry.isValid() && geometry.isValid() &&
        geometry != state.geometry && item->transform() == state.transform &&
        item->pos() == state.pos) {
      const QPointer<ItemStore> guard = store;
      const ItemId id = state.id;
      auto apply = [guard, id](const QVariant &value) {
        if (guard)
          TransformHandleItem::setGeometry(guard->item(id), value);
      };
      const QVariant before = state.geometry;
      composite->addAction(std::make_unique<CallbackAction>(
          tr("Resize"), [apply, before]() { apply(before); },
          [apply, geometry]() { apply(geometry); }));
    }

    if (state.isTextItem) {
      // Re-verify the item is still a LatexTextItem (safety check)
      auto *textItem = dynamic_cast<LatexTextItem *>(item);
      if (textItem) {
        QFont newFont = textItem->font();
        QPointF newPos = textItem->pos();
        // Compare point size specifically since resize only adjusts font size
        const bool fontChanged =
            newFont.pointSizeF() != state.font.pointSizeF();
        const QTransform newTransform = textItem->transform();
        if (fontChanged ||
            (newPos != state.pos && newTransform == state.transform)) {
          composite->addAction(std::make_unique<TextResizeAction>(
              state.id, store, state.font, newFont, state.pos, newPos));
        }
        // Rotating a text item only changes its transform; without this the
        // rotation was never recorded and Ctrl+Z skipped it.
        if (newTransform != state.transform) {
          composite->addAction(std::make_unique<TransformAction>(
              state.id, store, state.transform, newTransform, state.pos,
              newPos));
        }
      }
    } else {
      QTransform newTransform = item->transform();
      QPointF newPos = item->pos();
      if (newTransform != state.transform || newPos != state.pos) {
        composite->addAction(std::make_unique<TransformAction>(
            state.id, store, state.transform, newTransform, state.pos, newPos));
      }
    }
  }

  finishAttachments(*composite);
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }

  preTransformStates_.clear();
}

// ---------------------------------------------------------------------------
// Wire-aware selection expansion for transforms
// ---------------------------------------------------------------------------
// Replace selected WireItems with their connected elements so that
// transforms are applied to elements (wires auto-update via updatePath).
static QList<QGraphicsItem *>
expandWireSelection(const QList<QGraphicsItem *> &selected) {
  // Keep the selection's order (the first item is the reference for e.g.
  // Align Parallel) and skip duplicates.
  QList<QGraphicsItem *> result;
  QSet<QGraphicsItem *> seen;
  auto add = [&](QGraphicsItem *item) {
    if (item && !seen.contains(item)) {
      seen.insert(item);
      result.append(item);
    }
  };
  for (QGraphicsItem *item : selected) {
    auto *wire = qgraphicsitem_cast<WireItem *>(item);
    if (wire) {
      // A wire stands in for its elements, but never for locked ones
      // (individually or by their layer): those are not movable.
      for (QGraphicsItem *elem :
           {static_cast<QGraphicsItem *>(wire->sourceElement()),
            static_cast<QGraphicsItem *>(wire->destElement())})
        if (elem && (elem->flags() & QGraphicsItem::ItemIsMovable))
          add(elem);
    } else {
      add(item);
    }
  }
  return result;
}

void Canvas::flipSelection(bool horizontal) {
  settleSelectionDrag();
  ItemStore *store = itemStore();
  if (!scene_ || !store || hasDragInProgress())
    return;
  QList<QGraphicsItem *> targets;
  QRectF bounds;
  for (QGraphicsItem *item : expandWireSelection(scene_->selectedItems())) {
    if (isItemLocked(item) || !store->idForItem(item).isValid())
      continue;
    targets.append(item);
    bounds = bounds.united(item->sceneBoundingRect());
  }
  if (targets.isEmpty()) {
    // Nothing selected: the whole picture is meant.
    if (scene_->selectedItems().isEmpty())
      flipPage(horizontal);
    return;
  }
  const QPointF centre = bounds.center();
  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(targets, documentItems(), store, lockCheck());
  for (QGraphicsItem *item : targets) {
    const QTransform oldTransform = item->transform();
    const QPointF oldPos = item->pos();
    if (dynamic_cast<LatexTextItem *>(item) ||
        dynamic_cast<MermaidTextItem *>(item) ||
        dynamic_cast<TextOnPathItem *>(item) ||
        dynamic_cast<QGraphicsTextItem *>(item)) {
      // Mirrored writing is unreadable: only its place is mirrored.
      const QPointF offset = centre - item->sceneBoundingRect().center();
      item->moveBy(horizontal ? 2 * offset.x() : 0,
                   horizontal ? 0 : 2 * offset.y());
    } else {
      TransformHandleItem::scaleInScene(item, horizontal ? -1 : 1,
                                        horizontal ? 1 : -1, centre);
    }
    if (item->transform() != oldTransform || item->pos() != oldPos)
      composite->addAction(std::make_unique<TransformAction>(
          store->idForItem(item), store, oldTransform, item->transform(),
          oldPos, item->pos()));
  }
  follow.update();
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));
  if (composite->isEmpty())
    return;
  addAction(std::move(composite));
  updateTransformHandles();
  emit canvasModified();
}

void Canvas::scaleSelectedItems() {
  if (!scene_) {
    return;
  }

  QList<QGraphicsItem *> selected =
      expandWireSelection(scene_->selectedItems());
  if (selected.isEmpty()) {
    return;
  }

  ScaleDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  double sx = dialog.scaleX();
  double sy = dialog.scaleY();
  if (qFuzzyCompare(sx, 1.0) && qFuzzyCompare(sy, 1.0)) {
    return;
  }

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so re-read the selection instead of using stale pointers.
  selected = expandWireSelection(scene_->selectedItems());
  if (selected.isEmpty()) {
    return;
  }

  // Compute combined bounding center
  QRectF bounds;
  for (QGraphicsItem *item : selected) {
    bounds =
        bounds.united(item->mapToScene(item->boundingRect()).boundingRect());
  }
  QPointF center = bounds.center();

  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(selected, documentItems(), itemStore(),
                              lockCheck());

  for (QGraphicsItem *item : selected) {
    QTransform oldTransform = item->transform();
    QPointF oldPos = item->pos();

    // Scale about the common centre in scene space, keeping pos: composing
    // onto the full scene mapping also scales the translation part of an
    // earlier rotation (pre-multiplying made rotated items drift).
    const QTransform aboutCenter =
        QTransform::fromTranslate(-center.x(), -center.y()) *
        QTransform::fromScale(sx, sy) *
        QTransform::fromTranslate(center.x(), center.y());
    item->setTransform(
        oldTransform * QTransform::fromTranslate(oldPos.x(), oldPos.y()) *
        aboutCenter * QTransform::fromTranslate(-oldPos.x(), -oldPos.y()));

    // Record undo action
    if (sceneController_) {
      ItemId id = sceneController_->idForItem(item);
      if (id.isValid()) {
        composite->addAction(std::make_unique<TransformAction>(
            id, sceneController_->itemStore(), oldTransform, item->transform(),
            oldPos, item->pos()));
      }
    }
  }

  follow.update();
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }

  updateTransformHandles();
  emit canvasModified();
}

void Canvas::rotatePage(int quarterTurns) {
  if (!scene_)
    return;
  if (!pageFixed_) {
    emit statusMessage(tr("Open a picture or set a canvas size first."));
    return;
  }
  const QRectF page = scene_->sceneRect();
  const int turns = ((quarterTurns % 4) + 4) % 4;
  if (turns == 0)
    return;
  const QSize size = page.size().toSize();
  const QSize turned = turns % 2 ? size.transposed() : size;
  QTransform toNew;
  toNew.translate(page.left() + turned.width() / 2.0,
                  page.top() + turned.height() / 2.0);
  toNew.rotate(90 * turns);
  toNew.translate(-page.center().x(), -page.center().y());
  transformPage(toNew, turned);
}

void Canvas::flipPage(bool horizontal) {
  if (!scene_)
    return;
  if (!pageFixed_) {
    emit statusMessage(tr("Open a picture or set a canvas size first."));
    return;
  }
  const QRectF page = scene_->sceneRect();
  QTransform toNew;
  toNew.translate(page.center().x(), page.center().y());
  toNew.scale(horizontal ? -1 : 1, horizontal ? 1 : -1);
  toNew.translate(-page.center().x(), -page.center().y());
  transformPage(toNew, page.size().toSize());
}

void Canvas::transformPage(const QTransform &toNew, const QSize &newSize) {
  settleSelectionDrag();
  ItemStore *store = itemStore();
  if (!scene_ || !store || hasDragInProgress())
    return;
  finishInlineEditing();
  resetColorSelection();
  clearArea();

  // Everything on the page goes along, locked or hidden too. Wires follow
  // their pins.
  QList<QGraphicsItem *> targets, all;
  for (int i = 0; layerManager_ && i < layerManager_->layerCount(); ++i)
    all.append(layerManager_->layer(i)->items());
  for (QGraphicsItem *item : std::as_const(all))
    if (item && !item->parentItem() && item->type() != WireItem::Type &&
        store->idForItem(item).isValid())
      targets.append(item);

  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(targets, all, store, lockCheck());
  const bool mirrored = toNew.determinant() < 0;
  for (QGraphicsItem *item : targets) {
    const QTransform oldTransform = item->transform();
    const QPointF oldPos = item->pos();
    if (mirrored && (dynamic_cast<LatexTextItem *>(item) ||
                     dynamic_cast<MermaidTextItem *>(item) ||
                     dynamic_cast<TextOnPathItem *>(item) ||
                     dynamic_cast<QGraphicsTextItem *>(item))) {
      // Mirrored writing is unreadable: only its place is mirrored.
      const QPointF centre = item->sceneBoundingRect().center();
      const QPointF offset = toNew.map(centre) - centre;
      item->setPos(oldPos + offset);
    } else {
      const QPointF newPos = toNew.map(oldPos);
      item->setTransform(
          oldTransform * QTransform::fromTranslate(oldPos.x(), oldPos.y()) *
          toNew * QTransform::fromTranslate(-newPos.x(), -newPos.y()));
      item->setPos(newPos);
    }
    composite->addAction(std::make_unique<TransformAction>(
        store->idForItem(item), store, oldTransform, item->transform(), oldPos,
        item->pos()));
  }
  follow.update();
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));

  const QRectF oldRect = scene_->sceneRect();
  const QRectF newRect(oldRect.topLeft(), QSizeF(newSize));
  if (newRect != oldRect) {
    const QPointer<Canvas> self(this);
    const auto setRect = [self](const QRectF &rect) {
      if (!self || !self->scene_)
        return;
      self->scene_->setSceneRect(rect);
      self->showWholePage();
      self->viewport()->update();
    };
    setRect(newRect);
    composite->addAction(std::make_unique<CallbackAction>(
        tr("Page Size"), [setRect, oldRect]() { setRect(oldRect); },
        [setRect, newRect]() { setRect(newRect); }));
  }
  if (composite->isEmpty())
    return;
  addAction(std::move(composite));
  updateTransformHandles();
  viewport()->update();
  emit canvasModified();
}

void Canvas::rotateSelectedItems() {
  if (!scene_) {
    return;
  }

  QList<QGraphicsItem *> selected =
      expandWireSelection(scene_->selectedItems());
  if (selected.isEmpty()) {
    // Nothing selected: the whole picture is turned.
    if (!pageFixed_)
      return;
    const QStringList turns{tr("90\u00b0 clockwise"),
                            tr("90\u00b0 counter-clockwise"), tr("180\u00b0")};
    bool ok = false;
    const QString turn = QInputDialog::getItem(this, tr("Rotate Picture"),
                                               tr("Turn the whole picture:"),
                                               turns, 0, false, &ok);
    if (ok)
      rotatePage(turn == turns.at(0) ? 1 : turn == turns.at(1) ? -1 : 2);
    return;
  }

  RotationDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  double angle = dialog.angle();
  if (qFuzzyIsNull(angle)) {
    return;
  }

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so re-read the selection instead of using stale pointers.
  selected = expandWireSelection(scene_->selectedItems());
  if (selected.isEmpty()) {
    return;
  }

  // Compute combined bounding center
  QRectF bounds;
  for (QGraphicsItem *item : selected) {
    bounds =
        bounds.united(item->mapToScene(item->boundingRect()).boundingRect());
  }
  QPointF center = bounds.center();

  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(selected, documentItems(), itemStore(),
                              lockCheck());

  for (QGraphicsItem *item : selected) {
    QTransform oldTransform = item->transform();
    QPointF oldPos = item->pos();

    // Rotate around the combined center
    QPointF localCenter = item->mapFromScene(center);

    QTransform rotateTransform;
    rotateTransform.translate(localCenter.x(), localCenter.y());
    rotateTransform.rotate(angle);
    rotateTransform.translate(-localCenter.x(), -localCenter.y());

    item->setTransform(oldTransform * rotateTransform);

    // Keep the center fixed in scene space
    QPointF newCenterPos = item->mapToScene(localCenter);
    QPointF posAdjust = center - newCenterPos;
    item->setPos(item->pos() + posAdjust);

    // Record undo action
    if (sceneController_) {
      ItemId id = sceneController_->idForItem(item);
      if (id.isValid()) {
        composite->addAction(std::make_unique<TransformAction>(
            id, sceneController_->itemStore(), oldTransform, item->transform(),
            oldPos, item->pos()));
      }
    }
  }

  follow.update();
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }

  updateTransformHandles();
  emit canvasModified();
}

void Canvas::alignSelectedItems() {
  if (!scene_) {
    return;
  }

  const qsizetype count = scene_->selectedItems().size();
  if (count == 0) {
    emit statusMessage(tr("Select the objects to align first."));
    return;
  }

  AlignmentDialog dialog(static_cast<int>(count), this);
  if (dialog.exec() == QDialog::Accepted)
    alignSelection(dialog.alignmentMode());
}

void Canvas::positionSelection(AlignmentMode mode) {
  ItemStore *store = itemStore();
  if (!scene_ || !store)
    return;
  settleSelectionDrag();
  const QList<QGraphicsItem *> selected = scene_->selectedItems();
  const QSet<QGraphicsItem *> chosen(selected.cbegin(), selected.cend());

  // The objects to place. A shape's text and the arrows joining chosen
  // shapes are not objects of their own here: they follow.
  QList<QGraphicsItem *> shapes;
  for (QGraphicsItem *item : selected)
    if (Attachments::isShape(item))
      shapes.append(item);
  const auto joins = [&shapes](QGraphicsItem *item) {
    const Attachments::Connector line = Attachments::asConnector(item);
    if (!line)
      return false;
    const QLineF ends = Attachments::sceneLine(line);
    for (const QGraphicsItem *shape : shapes) {
      const QRectF near = shape->sceneBoundingRect().adjusted(-12, -12, 12, 12);
      if (near.contains(ends.p1()) || near.contains(ends.p2()))
        return true;
    }
    return false;
  };
  QSet<QGraphicsItem *> labels;
  const QList<QGraphicsItem *> drawing = documentItems();
  for (QGraphicsItem *item : selected)
    if (QGraphicsItem *label = Attachments::labelFor(item, drawing))
      labels.insert(label);
  QList<QGraphicsItem *> items;
  for (QGraphicsItem *item : selected) {
    if (item->parentItem() || item->type() == WireItem::Type ||
        isItemLocked(item) || !store->idForItem(item).isValid())
      continue;
    if (labels.contains(item) || joins(item))
      continue;
    items.append(item);
  }
  const bool spacing = mode == AlignmentMode::DistributeAcross ||
                       mode == AlignmentMode::DistributeDown;
  if (items.size() < (spacing ? 3 : 2))
    return;

  QRectF all;
  for (const QGraphicsItem *item : std::as_const(items))
    all |= item->sceneBoundingRect();

  QHash<QGraphicsItem *, QPointF> moves;
  if (spacing) {
    const bool across = mode == AlignmentMode::DistributeAcross;
    const auto start = [across](const QGraphicsItem *item) {
      const QRectF r = item->sceneBoundingRect();
      return across ? r.center().x() : r.center().y();
    };
    const auto length = [across](const QGraphicsItem *item) {
      const QRectF r = item->sceneBoundingRect();
      return across ? r.width() : r.height();
    };
    std::stable_sort(items.begin(), items.end(),
                     [&](QGraphicsItem *a, QGraphicsItem *b) {
                       return start(a) < start(b);
                     });
    qreal used = 0;
    for (const QGraphicsItem *item : std::as_const(items))
      used += length(item);
    // The outermost two stay; the gaps between neighbours become equal.
    const qreal first = start(items.first()) - length(items.first()) / 2;
    const qreal last = start(items.last()) + length(items.last()) / 2;
    const qreal gap = (last - first - used) / (items.size() - 1);
    qreal at = first;
    for (QGraphicsItem *item : std::as_const(items)) {
      const qreal by = at + length(item) / 2 - start(item);
      moves.insert(item, across ? QPointF(by, 0) : QPointF(0, by));
      at += length(item) + gap;
    }
  } else {
    for (QGraphicsItem *item : std::as_const(items)) {
      const QRectF r = item->sceneBoundingRect();
      QPointF by;
      switch (mode) {
      case AlignmentMode::Left:
        by.setX(all.left() - r.left());
        break;
      case AlignmentMode::Center:
        by.setX(all.center().x() - r.center().x());
        break;
      case AlignmentMode::Right:
        by.setX(all.right() - r.right());
        break;
      case AlignmentMode::Top:
        by.setY(all.top() - r.top());
        break;
      case AlignmentMode::Middle:
        by.setY(all.center().y() - r.center().y());
        break;
      case AlignmentMode::Bottom:
        by.setY(all.bottom() - r.bottom());
        break;
      default:
        break;
      }
      moves.insert(item, by);
    }
  }

  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(items, documentItems(), store, lockCheck());
  for (QGraphicsItem *item : std::as_const(items)) {
    const QPointF by = moves.value(item);
    if (by.manhattanLength() < 0.01)
      continue;
    const QPointF before = item->pos();
    item->setPos(before + by);
    composite->addAction(std::make_unique<MoveAction>(
        store->idForItem(item), store, before, item->pos()));
  }
  follow.update();
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));
  if (composite->isEmpty())
    return;
  addAction(std::move(composite));
  updateTransformHandles();
  emit canvasModified();
}

void Canvas::alignSelection(AlignmentMode mode) {
  if (!scene_)
    return;
  if (mode != AlignmentMode::AlignToAxes &&
      mode != AlignmentMode::AlignParallel &&
      mode != AlignmentMode::AlignPerpendicular) {
    positionSelection(mode);
    return;
  }

  QList<QGraphicsItem *> selected =
      expandWireSelection(scene_->selectedItems());
  // First selected object is the reference (Align Parallel etc.).
  if (ItemStore *store = itemStore()) {
    auto rank = [&](QGraphicsItem *item) {
      const qsizetype i = selectionOrder_.indexOf(store->idForItem(item));
      return i < 0 ? selectionOrder_.size() : i;
    };
    std::stable_sort(
        selected.begin(), selected.end(),
        [&](QGraphicsItem *a, QGraphicsItem *b) { return rank(a) < rank(b); });
  }
  if (selected.isEmpty()) {
    return;
  }

  // Helper to extract the current rotation angle from an item's transform
  auto extractRotation = [](QGraphicsItem *item) -> qreal {
    QTransform t = item->transform();
    return qRadiansToDegrees(qAtan2(t.m12(), t.m11()));
  };

  auto composite = std::make_unique<CompositeAction>();
  Attachments::Session follow(selected, documentItems(), itemStore(),
                              lockCheck());

  if (mode == AlignmentMode::AlignToAxes) {
    // Reset each item's rotation to 0 while keeping its center position
    for (QGraphicsItem *item : selected) {
      QTransform oldTransform = item->transform();
      QPointF oldPos = item->pos();

      qreal currentAngle = extractRotation(item);
      if (qFuzzyIsNull(currentAngle)) {
        continue;
      }

      QRectF itemBounds = item->mapToScene(item->boundingRect()).boundingRect();
      QPointF center = itemBounds.center();
      QPointF localCenter = item->mapFromScene(center);

      // Rotate by the negative of the current angle to reset to 0
      QTransform rotateTransform;
      rotateTransform.translate(localCenter.x(), localCenter.y());
      rotateTransform.rotate(-currentAngle);
      rotateTransform.translate(-localCenter.x(), -localCenter.y());

      item->setTransform(oldTransform * rotateTransform);

      QPointF newCenterPos = item->mapToScene(localCenter);
      QPointF posAdjust = center - newCenterPos;
      item->setPos(item->pos() + posAdjust);

      if (sceneController_) {
        ItemId id = sceneController_->idForItem(item);
        if (id.isValid()) {
          composite->addAction(std::make_unique<TransformAction>(
              id, sceneController_->itemStore(), oldTransform,
              item->transform(), oldPos, item->pos()));
        }
      }
    }
  } else if ((mode == AlignmentMode::AlignParallel ||
              mode == AlignmentMode::AlignPerpendicular) &&
             selected.size() >= 2) {
    // Compute target angle: same as first item (parallel) or +90°
    // (perpendicular)
    qreal targetAngle = extractRotation(selected.first());
    if (mode == AlignmentMode::AlignPerpendicular) {
      targetAngle += 90.0;
    }

    for (int i = 1; i < selected.size(); ++i) {
      QGraphicsItem *item = selected[i];
      QTransform oldTransform = item->transform();
      QPointF oldPos = item->pos();

      qreal currentAngle = extractRotation(item);
      qreal delta = targetAngle - currentAngle;
      if (qFuzzyIsNull(delta)) {
        continue;
      }

      QRectF itemBounds = item->mapToScene(item->boundingRect()).boundingRect();
      QPointF center = itemBounds.center();
      QPointF localCenter = item->mapFromScene(center);

      QTransform rotateTransform;
      rotateTransform.translate(localCenter.x(), localCenter.y());
      rotateTransform.rotate(delta);
      rotateTransform.translate(-localCenter.x(), -localCenter.y());

      item->setTransform(oldTransform * rotateTransform);

      QPointF newCenterPos = item->mapToScene(localCenter);
      QPointF posAdjust = center - newCenterPos;
      item->setPos(item->pos() + posAdjust);

      if (sceneController_) {
        ItemId id = sceneController_->idForItem(item);
        if (id.isValid()) {
          composite->addAction(std::make_unique<TransformAction>(
              id, sceneController_->itemStore(), oldTransform,
              item->transform(), oldPos, item->pos()));
        }
      }
    }
  }

  follow.update();
  if (std::unique_ptr<Action> followed = follow.takeAction())
    composite->addAction(std::move(followed));
  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }

  updateTransformHandles();
  emit canvasModified();
}

// The part of @p top reached by following @p childPath.
static QGraphicsItem *partAt(QGraphicsItem *top, const QList<int> &childPath) {
  for (int index : childPath) {
    if (!top)
      return nullptr;
    top = top->childItems().value(index);
  }
  return top;
}

void Canvas::restyleSelection(
    const QString &kind, const std::function<void(Style &)> &change,
    const QList<QPair<QGraphicsItem *, QColor>> &labels) {
  ItemStore *store = itemStore();
  if (!scene_ || !store)
    return;

  auto read = [](QGraphicsItem *item, Style &style) {
    if (dynamic_cast<QGraphicsPixmapItem *>(item)) {
      style.picture = Layer::ownOpacity(item); // only its opacity changes
      return true;
    }
    if (auto *stroke = dynamic_cast<BrushStrokeItem *>(item)) {
      style.text = stroke->color(); // a single colour, like text
      style.fixedAlpha = true;
    } else if (auto *text = dynamic_cast<LatexTextItem *>(item))
      style.text = text->textColor();
    else if (auto *plain = dynamic_cast<QGraphicsTextItem *>(item))
      style.text = plain->defaultTextColor();
    else if (auto *onPath = dynamic_cast<TextOnPathItem *>(item))
      style.text = onPath->textColor();
    else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
      style.pen = shape->pen();
      style.brush = shape->brush();
    } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(item))
      style.pen = line->pen();
    else
      return false;
    // Outlines drawn by the shape tools, and curves. Freehand strokes and the
    // heads of straight arrows stay solid.
    bool arrowHead = false;
    if (dynamic_cast<QGraphicsPolygonItem *>(item) && item->parentItem())
      for (QGraphicsItem *sibling : item->parentItem()->childItems())
        arrowHead |= dynamic_cast<QGraphicsLineItem *>(sibling) != nullptr;
    style.takesStrokeStyle =
        !arrowHead && (dynamic_cast<QGraphicsRectItem *>(item) ||
                       dynamic_cast<QGraphicsEllipseItem *>(item) ||
                       dynamic_cast<QGraphicsPolygonItem *>(item) ||
                       dynamic_cast<QGraphicsLineItem *>(item));
    style.takesFill =
        style.takesStrokeStyle && !dynamic_cast<QGraphicsLineItem *>(item);
    style.highlighter = item->data(AppConstants::HighlighterDataKey).toBool();
    if (item->data(AppConstants::CurveDataKey).toBool())
      style.takesStrokeStyle = true;
    if (const auto *box = dynamic_cast<BoxItem *>(item))
      style.corner = box->cornerRadius();
    return true;
  };
  const QPointer<Canvas> self(this);
  auto write = [self](QGraphicsItem *item, const Style &style) {
    if (item && style.picture >= 0) {
      item->setData(AppConstants::ItemOpacityDataKey,
                    style.picture < 1.0 ? QVariant(style.picture) : QVariant());
      // Its layer's opacity still applies; a group member gets that from
      // the group.
      Layer *layer = self && self->layerManager_ && !item->parentItem()
                         ? self->layerManager_->findLayerForItem(item)
                         : nullptr;
      item->setOpacity(style.picture * (layer ? layer->opacity() : 1.0));
      return;
    }
    if (auto *stroke = dynamic_cast<BrushStrokeItem *>(item))
      stroke->setColor(style.text);
    else if (auto *text = dynamic_cast<LatexTextItem *>(item))
      text->setTextColor(style.text);
    else if (auto *plain = dynamic_cast<QGraphicsTextItem *>(item))
      plain->setDefaultTextColor(style.text);
    else if (auto *onPath = dynamic_cast<TextOnPathItem *>(item))
      onPath->setTextColor(style.text);
    else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
      shape->setPen(style.pen);
      shape->setBrush(style.brush);
      if (auto *box = dynamic_cast<BoxItem *>(item); box && style.corner >= 0)
        box->setCornerRadius(style.corner);
    } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(item))
      line->setPen(style.pen);
  };
  auto same = [](const Style &a, const Style &b) {
    return a.pen == b.pen && a.brush == b.brush && a.text == b.text &&
           a.picture == b.picture && a.corner == b.corner;
  };

  // Every styleable part of the selection, looking into groups. Wires keep
  // their own look.
  QList<Restyle::Part> parts;
  std::function<void(QGraphicsItem *, const ItemId &, const QList<int> &)>
      collect =
          [&](QGraphicsItem *item, const ItemId &id, const QList<int> &path) {
            if (item->type() == WireItem::Type)
              return;
            Style style;
            if (read(item, style)) {
              parts.append({id, path, style, style});
            } else if (dynamic_cast<QGraphicsItemGroup *>(item)) {
              const QList<QGraphicsItem *> children = item->childItems();
              for (int i = 0; i < children.size(); ++i)
                collect(children.at(i), id, path + QList<int>{i});
            }
          };
  for (QGraphicsItem *item : scene_->selectedItems()) {
    const ItemId id = store->idForItem(item);
    if (id.isValid() && !isItemLocked(item))
      collect(item, id, {});
  }
  for (const auto &[label, ground] : labels) {
    const ItemId id = store->idForItem(label);
    if (!id.isValid() || label->isSelected() || isItemLocked(label))
      continue;
    const qsizetype first = parts.size();
    collect(label, id, {});
    for (qsizetype i = first; i < parts.size(); ++i) {
      parts[i].before.isLabel = parts[i].after.isLabel = true;
      parts[i].before.ground = parts[i].after.ground = ground;
    }
  }
  if (parts.isEmpty())
    return;

  bool extend = !kind.isEmpty() && restyle_ && restyle_->kind == kind &&
                restyle_->age.elapsed() < 800 &&
                restyle_->parts.size() == parts.size();
  for (int i = 0; extend && i < parts.size(); ++i) {
    // Same parts, still looking the way the last step left them.
    const Restyle::Part &last = restyle_->parts.at(i);
    extend = last.id == parts.at(i).id &&
             last.childPath == parts.at(i).childPath &&
             same(last.after, parts.at(i).before);
  }

  bool changed = false;
  for (Restyle::Part &part : parts) {
    change(part.after);
    if (part.before.text.isValid()) { // text only has a text colour
      part.after.pen = part.before.pen;
      part.after.brush = part.before.brush;
    }
    if (part.before.fixedAlpha)
      part.after.text.setAlpha(part.before.text.alpha());
    if (same(part.before, part.after))
      continue;
    changed = true;
    write(partAt(store->item(part.id), part.childPath), part.after);
  }
  if (!changed)
    return;

  if (extend) {
    for (int i = 0; i < parts.size(); ++i)
      restyle_->parts[i].after = parts.at(i).after;
    restyle_->age.restart();
  } else {
    restyle_ = std::make_shared<Restyle>();
    restyle_->kind = kind;
    restyle_->parts = parts;
    restyle_->age.start();
    QPointer<ItemStore> guard = store;
    const std::shared_ptr<Restyle> state = restyle_;
    auto apply = [guard, state, write](bool after) {
      for (const Restyle::Part &part : state->parts)
        if (guard)
          write(partAt(guard->item(part.id), part.childPath),
                after ? part.after : part.before);
    };
    addAction(std::make_unique<CallbackAction>(
        tr("Change Style"), [apply]() { apply(false); },
        [apply]() { apply(true); }));
  }
  updateTransformHandles();
  emit canvasModified();
}

void Canvas::changeColorOfSelectedItems() {
  if (!scene_)
    return;

  QList<QGraphicsItem *> selected = scene_->selectedItems();
  if (selected.isEmpty())
    return;

  // Try to detect the current color from the first selected item
  QColor defaultColor = currentPen_.color();
  for (QGraphicsItem *item : selected) {
    if (auto *latex = dynamic_cast<LatexTextItem *>(item)) {
      defaultColor = latex->textColor();
      break;
    } else if (auto *text = dynamic_cast<QGraphicsTextItem *>(item)) {
      defaultColor = text->defaultTextColor();
      break;
    } else if (auto *textOnPath = dynamic_cast<TextOnPathItem *>(item)) {
      defaultColor = textOnPath->textColor();
      break;
    } else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
      defaultColor = shape->pen().color();
      break;
    } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(item)) {
      defaultColor = line->pen().color();
      break;
    }
  }

  const QColor newColor = QColorDialog::getColor(
      defaultColor, this, "Change Color", QColorDialog::ShowAlphaChannel);
  if (newColor.isValid())
    restyleSelection(QString(), recolor(newColor));
}

void Canvas::perspectiveTransformSelectedItems() {
  if (!scene_) {
    return;
  }

  QList<QGraphicsItem *> selected =
      expandWireSelection(scene_->selectedItems());
  if (selected.isEmpty()) {
    return;
  }

  PerspectiveTransformDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so re-read the selection instead of using stale pointers.
  selected = expandWireSelection(scene_->selectedItems());
  if (selected.isEmpty()) {
    return;
  }

  // Compute combined bounding rect of selected items
  QRectF bounds;
  for (QGraphicsItem *item : selected) {
    bounds =
        bounds.united(item->mapToScene(item->boundingRect()).boundingRect());
  }

  QTransform perspective = dialog.perspectiveTransform(bounds);
  if (perspective.isIdentity()) {
    return;
  }

  auto composite = std::make_unique<CompositeAction>();

  for (QGraphicsItem *item : selected) {
    QTransform oldTransform = item->transform();
    QPointF oldPos = item->pos();

    // The perspective transform is defined in scene coordinates.
    // To apply it correctly we translate into scene space, apply the
    // perspective, then translate back into item-local space.
    //   localToScene = item->sceneTransform()
    //   newSceneTransform = localToScene * perspective
    // However setTransform() only sets the item-local transform (not
    // including pos), so we factor pos out.
    //
    // sceneTransform() == T(pos) * itemTransform
    // We want: T(newPos) * newItemTransform == oldScene * perspective
    //
    // Compute the full new scene matrix, then extract pos and local
    // transform separately.
    QTransform oldScene = item->sceneTransform();
    QTransform newScene = oldScene * perspective;

    // The position is the translation component of the scene transform
    // when the item-local transform has no translation itself (which is
    // the convention used throughout this codebase).  We use the origin
    // mapping to get the new position.
    QPointF newPos = newScene.map(QPointF(0, 0));

    // Remove the translation to get the pure local transform.
    QTransform newLocal =
        newScene * QTransform::fromTranslate(-newPos.x(), -newPos.y());

    item->setTransform(newLocal);
    item->setPos(newPos);

    // Record undo action
    if (sceneController_) {
      ItemId id = sceneController_->idForItem(item);
      if (id.isValid()) {
        composite->addAction(std::make_unique<TransformAction>(
            id, sceneController_->itemStore(), oldTransform, item->transform(),
            oldPos, item->pos()));
      }
    }
  }

  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }

  updateTransformHandles();
  emit canvasModified();
}

void Canvas::scaleActiveLayer() {
  if (!layerManager_ || !sceneController_) {
    return;
  }

  Layer *layer = layerManager_->activeLayer();
  if (!layer || layer->itemCount() == 0) {
    return;
  }
  if (layer->isLocked() || !layer->isVisible()) {
    emit statusMessage(
        tr("The active layer is %1; unlock/show it to resize "
           "it.")
            .arg(layer->isLocked() ? tr("locked") : tr("hidden")));
    return;
  }

  ScaleDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  double sx = dialog.scaleX();
  double sy = dialog.scaleY();
  if (qFuzzyCompare(sx, 1.0) && qFuzzyCompare(sy, 1.0)) {
    return;
  }

  // The modal dialog runs an event loop: the active layer may have been
  // removed or changed meanwhile.
  layer = layerManager_->activeLayer();
  if (!layer || layer->itemCount() == 0) {
    return;
  }

  // Save state for undo before scaling
  struct ItemState {
    ItemId id;
    QTransform transform;
    QPointF pos;
  };
  QList<ItemState> oldStates;
  for (const ItemId &id : layer->itemIds()) {
    QGraphicsItem *item = sceneController_->item(id);
    if (item) {
      oldStates.append({id, item->transform(), item->pos()});
    }
  }

  sceneController_->scaleLayer(layer, sx, sy);

  // Record undo actions
  auto composite = std::make_unique<CompositeAction>();
  for (const ItemState &state : oldStates) {
    QGraphicsItem *item = sceneController_->item(state.id);
    if (item) {
      composite->addAction(std::make_unique<TransformAction>(
          state.id, sceneController_->itemStore(), state.transform,
          item->transform(), state.pos, item->pos()));
    }
  }

  if (!composite->isEmpty()) {
    addAction(std::move(composite));
  }

  updateTransformHandles();
  emit canvasModified();
}

void Canvas::resizeCanvas() {
  if (!scene_)
    return;

  int oldW = static_cast<int>(scene_->sceneRect().width());
  int oldH = static_cast<int>(scene_->sceneRect().height());

  ResizeCanvasDialog dialog(oldW, oldH, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  int newW = dialog.getWidth();
  int newH = dialog.getHeight();
  if (newW == oldW && newH == oldH)
    return;

  // Compute offset based on anchor position
  int dw = newW - oldW;
  int dh = newH - oldH;
  qreal offsetX = 0, offsetY = 0;

  switch (dialog.getAnchor()) {
  case ResizeCanvasDialog::TopLeft:
    break;
  case ResizeCanvasDialog::TopCenter:
    offsetX = dw / 2.0;
    break;
  case ResizeCanvasDialog::TopRight:
    offsetX = dw;
    break;
  case ResizeCanvasDialog::MiddleLeft:
    offsetY = dh / 2.0;
    break;
  case ResizeCanvasDialog::Center:
    offsetX = dw / 2.0;
    offsetY = dh / 2.0;
    break;
  case ResizeCanvasDialog::MiddleRight:
    offsetX = dw;
    offsetY = dh / 2.0;
    break;
  case ResizeCanvasDialog::BottomLeft:
    offsetY = dh;
    break;
  case ResizeCanvasDialog::BottomCenter:
    offsetX = dw / 2.0;
    offsetY = dh;
    break;
  case ResizeCanvasDialog::BottomRight:
    offsetX = dw;
    offsetY = dh;
    break;
  }

  // Move existing items so they stay at the correct position relative to
  // the anchor, as one undoable step together with the size change (earlier
  // move/transform entries store absolute positions and would otherwise put
  // items back at pre-resize spots).
  auto composite = std::make_unique<CompositeAction>();
  ItemStore *store = itemStore();
  const QPointF offset(offsetX, offsetY);
  if (!offset.isNull()) {
    for (auto *item : scene_->items()) {
      if (!item)
        continue;
      if (item == eraserPreview_ || item == colorSelectionOverlay_)
        continue;
      // Children (group members, text editors) follow their parent; moving
      // them as well would shift them twice.
      if (item->parentItem() || item->type() == TransformHandleItem::Type)
        continue;
      const QPointF oldPos = item->pos();
      item->moveBy(offsetX, offsetY);
      const ItemId id = store ? store->idForItem(item) : ItemId();
      if (id.isValid())
        composite->addAction(
            std::make_unique<MoveAction>(id, store, oldPos, item->pos()));
    }
  }

  const QRectF oldRect = scene_->sceneRect();
  const QRectF newRect(0, 0, newW, newH);
  const bool hadPage = pageFixed_;
  setPage(QSize(newW, newH));
  QPointer<QGraphicsScene> scene = scene_;
  composite->addAction(std::make_unique<CallbackAction>(
      "Resize Canvas",
      [this, scene, oldRect, hadPage]() {
        if (!scene)
          return;
        scene->setSceneRect(oldRect);
        pageFixed_ = hadPage;
        viewport()->update();
      },
      [this, scene, newRect]() {
        if (!scene)
          return;
        scene->setSceneRect(newRect);
        pageFixed_ = true;
        viewport()->update();
      }));
  addAction(std::move(composite));
  showWholePage(); // so that the new edges are in view
  viewport()->update();
  emit canvasModified();
}

QList<QGraphicsPixmapItem *> Canvas::filterTargets() const {
  QList<QGraphicsPixmapItem *> pictures;
  if (!scene_ || !layerManager_)
    return pictures;
  const QList<QGraphicsItem *> selected = scene_->selectedItems();
  // With nothing selected, a filter is meant for the photo that was opened
  // (locked in place, so it cannot be selected) or the only picture there is.
  const QList<QGraphicsItem *> candidates =
      selected.isEmpty() ? scene_->items() : selected;
  QList<QGraphicsPixmapItem *> locked;
  for (QGraphicsItem *item : candidates) {
    auto *picture = dynamic_cast<QGraphicsPixmapItem *>(item);
    if (!picture || item == colorSelectionOverlay_ || !picture->isVisible())
      continue;
    Layer *layer = layerManager_->findLayerForItem(item->topLevelItem());
    if (!layer || layer->isLocked())
      continue;
    pictures.append(picture);
    if (item->data(0).toString() == QLatin1String("locked"))
      locked.append(picture);
  }
  if (!selected.isEmpty())
    return pictures;
  if (!locked.isEmpty())
    return locked;
  return pictures.size() == 1 ? pictures : QList<QGraphicsPixmapItem *>();
}

void Canvas::applyBlurToSelection() {
  if (!scene_ || !sceneController_)
    return;

  if (filterTargets().isEmpty()) {
    QMessageBox::information(
        this, "Blur", "Blur applies to pictures. Select a picture first.");
    return;
  }

  bool ok = false;
  int radius = QInputDialog::getInt(this, "Blur", "Radius:", 3, 1, 20, 1, &ok);
  if (!ok)
    return;

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so the targets are read only now.
  const QList<QGraphicsPixmapItem *> targets = filterTargets();

  showBusySpinner(tr("Applying blur…"));
  bool applied = false;
  // One command on several images is one undo step.
  auto filterStep = std::make_unique<CompositeAction>();
  for (QGraphicsPixmapItem *pixmapItem : targets) {
    QImage oldImage = pixmapItem->pixmap().toImage();
    QImage newImage = ImageFilters::blur(oldImage, radius);
    pixmapItem->setPixmap(QPixmap::fromImage(newImage));

    ItemId id = sceneController_->idForItem(pixmapItem);
    if (id.isValid()) {
      filterStep->addAction(std::make_unique<RasterPixmapAction>(
          id, sceneController_->itemStore(), oldImage, newImage));
    }
    applied = true;
  }
  if (!filterStep->isEmpty())
    addAction(std::move(filterStep));
  hideBusySpinner();

  if (applied)
    emit canvasModified();
}

void Canvas::applySharpenToSelection() {
  if (!scene_ || !sceneController_)
    return;

  if (filterTargets().isEmpty()) {
    QMessageBox::information(
        this, "Sharpen",
        "Sharpen applies to pictures. Select a picture first.");
    return;
  }

  bool ok = false;
  double strength = QInputDialog::getDouble(this, "Sharpen", "Strength:", 1.0,
                                            0.1, 5.0, 1, &ok);
  if (!ok)
    return;

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so the targets are read only now.
  const QList<QGraphicsPixmapItem *> targets = filterTargets();

  showBusySpinner(tr("Applying sharpen…"));
  bool applied = false;
  // One command on several images is one undo step.
  auto filterStep = std::make_unique<CompositeAction>();
  for (QGraphicsPixmapItem *pixmapItem : targets) {
    QImage oldImage = pixmapItem->pixmap().toImage();
    QImage newImage = ImageFilters::sharpen(oldImage, 3, strength);
    pixmapItem->setPixmap(QPixmap::fromImage(newImage));

    ItemId id = sceneController_->idForItem(pixmapItem);
    if (id.isValid()) {
      filterStep->addAction(std::make_unique<RasterPixmapAction>(
          id, sceneController_->itemStore(), oldImage, newImage));
    }
    applied = true;
  }
  if (!filterStep->isEmpty())
    addAction(std::move(filterStep));
  hideBusySpinner();

  if (applied)
    emit canvasModified();
}

void Canvas::applyScanDocumentToSelection() {
  if (!scene_ || !sceneController_)
    return;

  const bool hasPixmapSelection = !filterTargets().isEmpty();

  ScanDocumentDialog dialog(hasPixmapSelection, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so the targets are read only now.
  const QList<QGraphicsPixmapItem *> targets = filterTargets();

  ImageFilters::ScanDocumentOptions opts;
  opts.hardBinarize = dialog.hardBinarize();
  opts.threshold = dialog.threshold();
  opts.sharpenStrength = dialog.sharpenStrength();
  opts.whitePoint = dialog.whitePoint();
  opts.noiseLevel = dialog.noiseLevel();
  opts.sepiaEnabled = dialog.sepiaEnabled();
  opts.sepiaStrength = dialog.sepiaStrength();
  opts.vignetteEnabled = dialog.vignetteEnabled();
  opts.vignetteStrength = dialog.vignetteStrength();

  if (dialog.target() == ScanDocumentDialog::WholeCanvas) {
    // Flatten the entire visible canvas to a raster image, apply filter,
    // place result as a new pixmap item
    QRectF sr = pageFixed_ ? scene_->sceneRect()
                           : visibleBounds(documentItems()).toAlignedRect();
    if (sr.isEmpty())
      sr = scene_->itemsBoundingRect();
    if (sr.isEmpty())
      return;

    if (!activeLayerAcceptsNewItems())
      return; // the result is added to the active layer
    showBusySpinner(tr("Applying scan document filter…"));

    // Render current canvas to image
    // Document content only: a plain scene render would bake selection
    // outlines, transform handles and tool previews into the result.
    const QImage canvasImage = renderItemsToImage(
        documentItems(), sr, QImage::Format_ARGB32, backgroundColor_);

    QImage newImage = ImageFilters::scanDocument(canvasImage, opts);
    hideBusySpinner();

    // Place result as a new pixmap item on top
    QGraphicsPixmapItem *pixmapItem =
        new QGraphicsPixmapItem(QPixmap::fromImage(newImage));
    pixmapItem->setPos(sr.topLeft());
    pixmapItem->setFlag(QGraphicsItem::ItemIsSelectable, true);
    pixmapItem->setFlag(QGraphicsItem::ItemIsMovable, true);

    if (sceneController_) {
      sceneController_->addItem(pixmapItem);
    } else {
      scene_->addItem(pixmapItem);
    }
    addDrawAction(pixmapItem);

    scene_->clearSelection();
    pixmapItem->setSelected(true);
    emit canvasModified();
    return;
  }

  // Apply to selected pixmap elements
  showBusySpinner(tr("Applying scan document filter…"));
  bool applied = false;
  // One command on several images is one undo step.
  auto filterStep = std::make_unique<CompositeAction>();
  for (QGraphicsPixmapItem *pixmapItem : targets) {
    QImage oldImage = pixmapItem->pixmap().toImage();
    QImage newImage = ImageFilters::scanDocument(oldImage, opts);
    pixmapItem->setPixmap(QPixmap::fromImage(newImage));

    ItemId id = sceneController_->idForItem(pixmapItem);
    if (id.isValid()) {
      filterStep->addAction(std::make_unique<RasterPixmapAction>(
          id, sceneController_->itemStore(), oldImage, newImage));
    }
    applied = true;
  }
  if (!filterStep->isEmpty())
    addAction(std::move(filterStep));
  hideBusySpinner();

  if (applied)
    emit canvasModified();
}

void Canvas::applyColorCurvesToSelection() {
  if (!scene_ || !sceneController_)
    return;

  const bool hasPixmapSelection = !filterTargets().isEmpty();

  ColorCurvesDialog dialog(hasPixmapSelection, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  // The modal dialog runs an event loop: items could have been deleted
  // meanwhile, so the targets are read only now.
  const QList<QGraphicsPixmapItem *> targets = filterTargets();

  ImageFilters::LevelsOptions opts;
  opts.inputBlack = dialog.inputBlack();
  opts.inputWhite = dialog.inputWhite();
  opts.gamma = dialog.gamma();
  opts.redInputBlack = dialog.redInputBlack();
  opts.redInputWhite = dialog.redInputWhite();
  opts.redGamma = dialog.redGamma();
  opts.greenInputBlack = dialog.greenInputBlack();
  opts.greenInputWhite = dialog.greenInputWhite();
  opts.greenGamma = dialog.greenGamma();
  opts.blueInputBlack = dialog.blueInputBlack();
  opts.blueInputWhite = dialog.blueInputWhite();
  opts.blueGamma = dialog.blueGamma();
  opts.brightness = dialog.brightness();
  opts.contrast = dialog.contrast();

  if (dialog.target() == ColorCurvesDialog::WholeCanvas) {
    QRectF sr = pageFixed_ ? scene_->sceneRect()
                           : visibleBounds(documentItems()).toAlignedRect();
    if (sr.isEmpty())
      sr = scene_->itemsBoundingRect();
    if (sr.isEmpty())
      return;

    if (!activeLayerAcceptsNewItems())
      return; // the result is added to the active layer
    showBusySpinner(tr("Adjusting color levels…"));

    // Document content only: a plain scene render would bake selection
    // outlines, transform handles and tool previews into the result.
    const QImage canvasImage = renderItemsToImage(
        documentItems(), sr, QImage::Format_ARGB32, backgroundColor_);

    QImage newImage = ImageFilters::adjustLevels(canvasImage, opts);
    hideBusySpinner();

    QGraphicsPixmapItem *pixmapItem =
        new QGraphicsPixmapItem(QPixmap::fromImage(newImage));
    pixmapItem->setPos(sr.topLeft());
    pixmapItem->setFlag(QGraphicsItem::ItemIsSelectable, true);
    pixmapItem->setFlag(QGraphicsItem::ItemIsMovable, true);

    if (sceneController_) {
      sceneController_->addItem(pixmapItem);
    } else {
      scene_->addItem(pixmapItem);
    }
    addDrawAction(pixmapItem);

    scene_->clearSelection();
    pixmapItem->setSelected(true);
    emit canvasModified();
    return;
  }

  // Apply to selected pixmap elements
  showBusySpinner(tr("Adjusting color levels…"));
  bool applied = false;
  // One command on several images is one undo step.
  auto filterStep = std::make_unique<CompositeAction>();
  for (QGraphicsPixmapItem *pixmapItem : targets) {
    QImage oldImage = pixmapItem->pixmap().toImage();
    QImage newImage = ImageFilters::adjustLevels(oldImage, opts);
    pixmapItem->setPixmap(QPixmap::fromImage(newImage));

    ItemId id = sceneController_->idForItem(pixmapItem);
    if (id.isValid()) {
      filterStep->addAction(std::make_unique<RasterPixmapAction>(
          id, sceneController_->itemStore(), oldImage, newImage));
    }
    applied = true;
  }
  if (!filterStep->isEmpty())
    addAction(std::move(filterStep));
  hideBusySpinner();

  if (applied)
    emit canvasModified();
}

void Canvas::exportSingleElementToPNG() {
  finishInlineEditing(); // include text still being typed
  if (!scene_)
    return;

  QList<QGraphicsItem *> selected = scene_->selectedItems();
  if (selected.isEmpty())
    return;

  // Take only the first selected item
  QGraphicsItem *item = nullptr;
  for (QGraphicsItem *candidate : selected) {
    if (candidate && candidate != eraserPreview_ &&
        candidate != backgroundImage_ && candidate != colorSelectionOverlay_) {
      item = candidate->topLevelItem(); // renderItems() keeps top-level items
      break;
    }
  }
  if (!item)
    return;

  QString selectedFilter;
  QString fileName = FileDialogs::getSave(
      this, "Export Element (Lossless)", "",
      "PNG (*.png);;TIFF (*.tiff *.tif);;BMP (*.bmp)", &selectedFilter);
  if (fileName.isEmpty())
    return;
  const QString suffix = QFileInfo(fileName).suffix().toLower();
  if (suffix != "png" && suffix != "tif" && suffix != "tiff" &&
      suffix != "bmp") {
    // Without a known extension there is no format to write.
    const QString extension = selectedFilter.startsWith("TIFF")  ? ".tiff"
                              : selectedFilter.startsWith("BMP") ? ".bmp"
                                                                 : ".png";
    fileName = withSuffixConfirmed(this, fileName, fileName + extension);
    if (fileName.isEmpty())
      return;
  }

  // If it's a pixmap item, save its native pixmap directly (no re-render)
  auto *pixmapItem = dynamic_cast<QGraphicsPixmapItem *>(item);
  if (pixmapItem) {
    if (!pixmapItem->pixmap().save(fileName)) {
      QMessageBox::warning(this, "Export Failed",
                           QString("Could not write %1.").arg(fileName));
    }
    return;
  }

  // Other items: render just this item (children included) at its native
  // size in scene units.
  const QRectF bounds = item->sceneBoundingRect();
  if (bounds.isEmpty())
    return;
  const QImage image = renderItemsToImage({item}, bounds, QImage::Format_ARGB32,
                                          Qt::transparent);
  if (!image.save(fileName)) {
    QMessageBox::warning(this, "Export Failed",
                         QString("Could not write %1.").arg(fileName));
  }
}

// ---------------------------------------------------------------------------
// Wire helper: find the nearest electronics-element pin to a scene position.
// ---------------------------------------------------------------------------

ElectronicsElementItem *
Canvas::findElectronicsElementNear(const QPointF &scenePos,
                                   int &pinIndex) const {
  pinIndex = -1;
  if (!scene_)
    return nullptr;

  ElectronicsElementItem *bestElem = nullptr;
  int bestPin = -1;
  qreal bestDist = 20.0; // max snap distance in scene units

  const QList<QGraphicsItem *> items = scene_->items();
  for (QGraphicsItem *item : items) {
    auto *elem = dynamic_cast<ElectronicsElementItem *>(item);
    if (!elem)
      continue;
    int idx = elem->nearestPin(scenePos, bestDist);
    if (idx >= 0) {
      qreal d = QLineF(elem->pinScenePos(idx), scenePos).length();
      if (d < bestDist) {
        bestDist = d;
        bestElem = elem;
        bestPin = idx;
      }
    }
  }

  pinIndex = bestPin;
  return bestElem;
}

// ---------------------------------------------------------------------------
// Wire helper: check if a wire already connects the same two pins.
// ---------------------------------------------------------------------------

bool Canvas::wireAlreadyExists(ElectronicsElementItem *a, int ap,
                               ElectronicsElementItem *b, int bp) const {
  if (!scene_)
    return false;
  for (QGraphicsItem *item : scene_->items()) {
    auto *w = qgraphicsitem_cast<WireItem *>(item);
    if (!w)
      continue;
    if ((w->sourceElement() == a && w->sourcePin() == ap &&
         w->destElement() == b && w->destPin() == bp) ||
        (w->sourceElement() == b && w->sourcePin() == bp &&
         w->destElement() == a && w->destPin() == ap))
      return true;
  }
  return false;
}

void Canvas::placeElement(const QString &elementId) {
  // Clicked in the library: the middle of the view, nudged down-right past
  // any element already there so repeated clicks don't stack invisibly.
  QPointF center = mapToScene(viewport()->rect().center());
  if (scene_) {
    for (int step = 0; step < 20; ++step) {
      bool occupied = false;
      for (QGraphicsItem *other :
           scene_->items(QRectF(center - QPointF(4, 4), QSizeF(8, 8)))) {
        if (!other->parentItem() && !diagramElementId(other).isEmpty()) {
          occupied = true;
          break;
        }
      }
      if (!occupied)
        break;
      center += QPointF(24, 24);
    }
  }
  placeElementAt(elementId, center);
}

void Canvas::placeElementAt(const QString &elementId,
                            const QPointF &sceneCenter) {
  if (!scene_ || !activeLayerAcceptsNewItems())
    return;

  QGraphicsItem *item = createDiagramElement(elementId);
  if (!item)
    return;

  QRectF br = item->boundingRect();
  QPointF center =
      (snapToGrid_ || snapToObject_) ? snapPoint(sceneCenter) : sceneCenter;
  item->setPos(center.x() - br.width() / 2.0, center.y() - br.height() / 2.0);

  // Add to scene via SceneController
  if (sceneController_) {
    sceneController_->addItem(item);
  } else {
    scene_->addItem(item);
  }
  addDrawAction(item);
  emit canvasModified();
  // Select it, so it can be moved or deleted right away.
  scene_->clearSelection();
  item->setSelected(true);
}

void Canvas::showBusySpinner(const QString &text) {
  if (busySpinner_) {
    busySpinner_->setGeometry(rect());
    busySpinner_->start(text);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
  }
}

void Canvas::hideBusySpinner() {
  if (busySpinner_)
    busySpinner_->stop();
}
