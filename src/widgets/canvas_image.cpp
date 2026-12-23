/**
 * @file canvas_image.cpp
 * @brief Canvas: the page, opening and inserting images, copy as picture and
 *        the text and fill settings.
 */
#include "../core/document_exporter.h"
#include "../core/fill_utils.h"
#include "../core/item_store.h"
#include "../core/recent_files_manager.h"
#include "../core/scene_controller.h"
#include "attachments.h"
#include "canvas.h"
#include "file_dialogs.h"
#include "latex_text_item.h"
#include <QAbstractGraphicsShapeItem>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QMessageBox>
#include <QScrollBar>
#include <algorithm>
#include <cmath>

namespace {

/// Read an image the way it is meant to be seen (phone photos carry their
/// rotation in metadata).
QImage readImage(const QString &fileName) {
  QImageReader reader(fileName);
  reader.setAutoTransform(true);
  return reader.read();
}

/// Whether anything shows through. (Screenshots often carry an alpha channel
/// that is opaque everywhere.)
bool hasTransparency(const QImage &image) {
  if (!image.hasAlphaChannel())
    return false;
  const QImage pixels = image.convertToFormat(QImage::Format_ARGB32);
  for (int y = 0; y < pixels.height(); ++y) {
    const auto *row = reinterpret_cast<const QRgb *>(pixels.constScanLine(y));
    for (int x = 0; x < pixels.width(); ++x)
      if (qAlpha(row[x]) < 255)
        return true;
  }
  return false;
}

void lockItem(QGraphicsItem *item) {
  item->setData(0, QStringLiteral("locked"));
  item->setFlag(QGraphicsItem::ItemIsSelectable, false);
  item->setFlag(QGraphicsItem::ItemIsMovable, false);
}

} // namespace

void Canvas::setPage(const QSize &size) {
  scene_->setSceneRect(0, 0, size.width(), size.height());
  pageFixed_ = true;
  viewport()->update();
}

bool Canvas::isDocumentEmpty() const {
  if (backgroundImage_ || !layerManager_)
    return false;
  for (int i = 0; i < layerManager_->layerCount(); ++i) {
    Layer *layer = layerManager_->layer(i);
    if (layer && !layer->items().isEmpty())
      return false;
  }
  return true;
}

void Canvas::showWholePage() {
  const QRectF page = scene_->sceneRect();
  if (page.width() <= viewport()->width() &&
      page.height() <= viewport()->height()) {
    zoomReset();
    centerOn(page.center());
  } else {
    fitRectInView(page);
  }
}

QGraphicsPixmapItem *Canvas::addImageItem(const QImage &image, Layer *layer) {
  // One picture pixel is one page unit, whatever the file claims (Qt reads
  // "name@2x.png" as doubly dense).
  QImage pixels = image;
  pixels.setDevicePixelRatio(1);
  auto *item = new QGraphicsPixmapItem(QPixmap::fromImage(pixels));
  item->setTransformationMode(Qt::SmoothTransformation);
  item->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
  if (sceneController_) {
    if (layer)
      sceneController_->addItem(item, layer);
    else
      sceneController_->addItem(item);
  } else {
    scene_->addItem(item);
  }
  return item;
}

bool Canvas::openImageDocument(const QString &fileName) {
  if (!scene_ || !layerManager_)
    return false;
  const QImage image = readImage(fileName);
  if (image.isNull()) {
    reportProblem(
        tr("Open Failed"),
        tr("Could not open image: %1").arg(QDir::toNativeSeparators(fileName)));
    return false;
  }
  if (discardChangesHandler_ && !discardChangesHandler_())
    return false;

  resetDocument();
  const QFileInfo info(fileName);
  currentFilePath_.clear(); // Save must not overwrite the picture itself
  suggestedSavePath_ = info.absoluteDir().filePath(info.completeBaseName() +
                                                   QStringLiteral(".fspd"));
  // Keep transparency where the picture has it, so exports keep it too.
  backgroundColor_ =
      hasTransparency(image) ? QColor(Qt::transparent) : QColor(Qt::white);
  eraserPen_.setColor(backgroundColor_);
  scene_->setBackgroundBrush(backgroundColor_);
  scene_->setProperty("documentBackground", backgroundColor_);
  ensurePenContrast();
  setPage(image.size());

  if (Layer *photo = layerManager_->layer(0)) {
    photo->setName(info.completeBaseName());
    lockItem(addImageItem(image, photo));
    layerManager_->notifyLayerChanged(photo);
  }
  if (Layer *drawing = layerManager_->createLayer(tr("Drawing")))
    layerManager_->setActiveLayer(drawing->id());
  layerManager_->updateLayerZOrder();

  resetTransform();
  currentZoom_ = 1.0;
  showWholePage();
  if (!unattended_)
    RecentFilesManager::instance().addRecentFile(fileName);
  emit documentLoaded(); // nothing to save until something is changed
  emit statusMessage(tr("The picture is locked on its own layer. Draw on top, "
                        "or press X to crop, cut out or hide parts of it."));
  return true;
}

QGraphicsPixmapItem *Canvas::insertImage(const QImage &image,
                                         const QPointF &centre,
                                         const QString &name) {
  if (image.devicePixelRatio() != 1.0) {
    QImage pixels = image;
    pixels.setDevicePixelRatio(1);
    return insertImage(pixels, centre, name);
  }
  if (!scene_ || image.isNull() || !activeLayerAcceptsNewItems())
    return nullptr;
  settleSelectionDrag();

  if (isDocumentEmpty() && !pageFixed_) {
    // A picture dropped or pasted onto a fresh canvas is what the user is
    // going to work on: give it a page of its own size.
    const QRectF oldRect = scene_->sceneRect();
    const QColor oldBackground = backgroundColor_;
    const QColor newBackground =
        hasTransparency(image) ? QColor(Qt::transparent) : QColor(Qt::white);
    auto apply = [this](const QRectF &rect, const QColor &background,
                        bool page) {
      scene_->setSceneRect(rect);
      pageFixed_ = page;
      backgroundColor_ = background;
      eraserPen_.setColor(background);
      scene_->setBackgroundBrush(background);
      scene_->setProperty("documentBackground", background);
      viewport()->update();
    };
    const QRectF newRect(QPointF(), QSizeF(image.size()));
    apply(newRect, newBackground, true);
    ensurePenContrast();

    auto composite = std::make_unique<CompositeAction>();
    composite->addAction(std::make_unique<CallbackAction>(
        tr("Set Page"),
        [apply, oldRect, oldBackground]() {
          apply(oldRect, oldBackground, false);
        },
        [apply, newRect, newBackground]() {
          apply(newRect, newBackground, true);
        }));
    QGraphicsPixmapItem *item = addImageItem(image, nullptr);
    if (auto action = prepareDrawAction(item))
      composite->addAction(std::move(action));
    const ItemId id =
        itemStore() ? itemStore()->idForItem(item) : ItemId(); // before lock
    if (id.isValid())
      setItemsLocked({id}, true);
    addAction(std::move(composite));
    showWholePage();
    emit canvasModified();
    emit statusMessage(
        tr("The picture is now the page, locked in place. Right-click it to "
           "unlock it."));
    return item;
  }

  // Keep every pixel: a large picture is only shown smaller.
  const QRectF room = pageFixed_
                          ? scene_->sceneRect()
                          : mapToScene(viewport()->rect()).boundingRect();
  const qreal factor = qMin(1.0, qMin(0.8 * room.width() / image.width(),
                                      0.8 * room.height() / image.height()));
  const QSizeF shown = QSizeF(image.size()) * factor;
  QPointF topLeft = centre - QPointF(shown.width(), shown.height()) / 2.0;
  if (pageFixed_) {
    topLeft.setX(
        qBound(room.left(), topLeft.x(), room.right() - shown.width()));
    topLeft.setY(
        qBound(room.top(), topLeft.y(), room.bottom() - shown.height()));
  }

  QGraphicsPixmapItem *item = addImageItem(image, nullptr);
  item->setTransform(QTransform::fromScale(factor, factor));
  item->setPos(std::round(topLeft.x()), std::round(topLeft.y()));
  if (!name.isEmpty())
    item->setToolTip(name);
  addDrawAction(item);
  // Ready to be moved and resized.
  emit selectionToolRequested();
  setShape("Selection");
  scene_->clearSelection();
  item->setSelected(true);
  updateTransformHandles();
  emit canvasModified();
  return item;
}

void Canvas::insertImageFile() {
  const QString fileName = FileDialogs::getOpen(
      this, tr("Insert Image"), "",
      "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.tiff *.tif);;All (*)");
  if (fileName.isEmpty())
    return;
  const QImage image = readImage(fileName);
  if (image.isNull()) {
    QMessageBox::warning(
        this, tr("Insert Failed"),
        tr("Could not open image: %1").arg(QDir::toNativeSeparators(fileName)));
    return;
  }
  insertImage(image, mapToScene(viewport()->rect().center()),
              QFileInfo(fileName).fileName());
}

void Canvas::adoptBaseImage(const QPixmap &pixmap, const QPointF &pos,
                            bool visible) {
  if (!layerManager_ || pixmap.isNull())
    return;
  Layer *layer = layerManager_->createLayer(tr("Background"));
  if (!layer)
    return;
  const QUuid layerId = layer->id();
  const QUuid active = layerManager_->activeLayer()
                           ? layerManager_->activeLayer()->id()
                           : QUuid();
  layerManager_->moveLayer(layerManager_->layerCount() - 1, 0);
  Layer *bottom = layerManager_->layer(layerId);
  QGraphicsPixmapItem *item = addImageItem(pixmap.toImage(), bottom);
  item->setPos(pos);
  item->setVisible(visible);
  lockItem(item);
  if (!active.isNull() && active != layerId)
    layerManager_->setActiveLayer(active);
  layerManager_->updateLayerZOrder();
  pageFixed_ = true;
}

QImage Canvas::renderDocumentArea(const QRectF &area,
                                  const QList<QGraphicsItem *> &only) const {
  DocumentExporter exporter(layerManager_, backgroundImage_,
                            only.isEmpty() ? backgroundColor_
                                           : QColor(Qt::transparent));
  if (!only.isEmpty())
    exporter.setItems(only);

  // Enough pixels to keep the sharpest picture in the area at full size.
  qreal density = 1.0;
  for (QGraphicsItem *item : scene_->items(area)) {
    auto *image = dynamic_cast<QGraphicsPixmapItem *>(item);
    if (!image || !image->isVisible())
      continue;
    const QTransform t = image->sceneTransform();
    const qreal scale = std::sqrt(std::abs(t.determinant()));
    if (scale > 0)
      density = qMax(density, image->pixmap().devicePixelRatio() / scale);
  }
  density = qMin(density,
                 8192.0 / qMax<qreal>(1.0, qMax(area.width(), area.height())));
  const QSize size(qMax(1, qRound(area.width() * density)),
                   qMax(1, qRound(area.height() * density)));
  return exporter.renderImage(area, size, QImage::Format_ARGB32);
}

void Canvas::copyAsImage() {
  if (!scene_ || !layerManager_)
    return;
  finishInlineEditing();
  if (hasArea()) {
    copyArea();
    return;
  }
  const QList<QGraphicsItem *> selected = exportableSelection();
  QRectF area;
  if (!selected.isEmpty()) {
    area = visibleBounds(selected).adjusted(-4, -4, 4, 4);
  } else if (pageFixed_) {
    area = scene_->sceneRect();
  } else {
    DocumentExporter exporter(layerManager_, backgroundImage_,
                              backgroundColor_);
    exporter.setFallbackRect(scene_->sceneRect());
    area = exporter.contentRect();
  }
  const QImage image = renderDocumentArea(area, selected);
  if (image.isNull())
    return;
  QApplication::clipboard()->setImage(image);
  emit statusMessage(
      tr("Copied a %1×%2 picture of the %3")
          .arg(image.width())
          .arg(image.height())
          .arg(selected.isEmpty() ? tr("drawing") : tr("selection")));
}

QBrush Canvas::newShapeBrush() const {
  if (!fillShapes_)
    return QBrush();
  return makeFillBrush(fillBrush_.style(),
                       shapeFill_.isValid() ? shapeFill_ : currentPen_.color());
}

void Canvas::setShapeFillColor(const QColor &color) {
  shapeFill_ = color;
  if (color.isValid() && !fillShapes_) {
    fillShapes_ = true; // picking a fill colour means "fill them"
    emit filledShapesChanged(fillShapes_);
  }
  applyShapeFill(color);
}

void Canvas::applyShapeFill(const QColor &color) {
  if (!scene_)
    return;
  // Labels of the shapes whose ground is about to change.
  QList<QPair<QGraphicsItem *, QColor>> labels;
  const QList<QGraphicsItem *> all = documentItems();
  for (QGraphicsItem *item : scene_->selectedItems()) {
    auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item);
    if (!shape || !Attachments::isShape(shape) || isItemLocked(shape) ||
        (!fillShapes_ && shape->brush().style() == Qt::NoBrush))
      continue;
    if (QGraphicsItem *label = Attachments::labelOf(shape, all))
      labels.append({label, shape->pen().color()});
  }
  restyleSelection(
      QStringLiteral("fill"),
      [this, color](Style &style) {
        if (style.isLabel) {
          // Keep the writing readable on its new ground; without a fill it
          // goes back to the colour of the outline.
          const QColor ground = color.isValid() ? color : style.ground;
          style.text = !fillShapes_                ? style.ground
                       : qGray(ground.rgb()) > 140 ? QColor(Qt::black)
                                                   : QColor(Qt::white);
        } else if (style.takesFill) {
          const QColor fill = color.isValid() ? color : style.pen.color();
          style.brush = fillShapes_ ? makeFillBrush(fillBrush_.style(), fill)
                                    : QBrush();
        }
      },
      labels);
}

int Canvas::newTextSize() const {
  if (textSize_ > 0)
    return textSize_;
  // Follow the brush size, but never smaller on screen than normal text: a
  // large photo viewed at 25% needs large lettering.
  const qreal size = qMax(qMax(12.0, currentPen_.width() * 3.0),
                          14.0 / qMax(0.05, currentZoom_));
  return qBound(12, qRound(size), 200);
}

void Canvas::setTextSize(int pointSize) {
  textSize_ = qBound(0, pointSize, 400);
  ItemStore *store = itemStore();
  if (!scene_ || !store || textSize_ == 0)
    return;
  auto composite = std::make_unique<CompositeAction>();
  QPointer<ItemStore> guard = store;
  const QList<QGraphicsItem *> all = documentItems();
  // A selected box stands for the writing in it, too.
  const QList<QGraphicsItem *> targets = withLabels(scene_->selectedItems());
  for (QGraphicsItem *item : targets) {
    auto *text = dynamic_cast<LatexTextItem *>(item);
    const ItemId id = store->idForItem(item);
    if (!text || !id.isValid() || isItemLocked(item))
      continue;
    const QFont before = text->font();
    QFont after = before;
    after.setPointSize(textSize_);
    if (after == before)
      continue;
    const bool isShapeLabel =
        std::any_of(all.cbegin(), all.cend(), [&](QGraphicsItem *shape) {
          return Attachments::isShape(shape) &&
                 Attachments::labelOf(shape, all) == text;
        });
    const QPointF centre = text->mapToScene(text->visibleCentre());
    auto apply = [guard, id](const QFont &font) {
      if (auto *target =
              guard ? dynamic_cast<LatexTextItem *>(guard->item(id)) : nullptr)
        target->setFont(font);
    };
    apply(after);
    composite->addAction(std::make_unique<CallbackAction>(
        tr("Text Size"), [apply, before]() { apply(before); },
        [apply, after]() { apply(after); }));
    if (isShapeLabel) {
      // It grows about its middle, so it remains the shape's label.
      const QPointF from = text->pos();
      text->setPos(from + centre - text->mapToScene(text->visibleCentre()));
      composite->addAction(
          std::make_unique<MoveAction>(id, store, from, text->pos()));
    }
  }
  if (composite->isEmpty())
    return;
  addAction(std::move(composite));
  updateTransformHandles();
  emit canvasModified();
}
