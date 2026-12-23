/**
 * @file canvas_area.cpp
 * @brief Canvas: the Select Area tool (cut out, copy, crop, hide details).
 *
 * The area is not a scene item: it is drawn over the view, so nothing else
 * (export, save, selection, erasers) can ever pick it up.
 */
#include "../core/app_constants.h"
#include "../core/item_store.h"
#include "../core/region_ops.h"
#include "../core/scene_controller.h"
#include "attachments.h"
#include "canvas.h"
#include "raster_layer_item.h"
#include "search_bar.h"
#include "transform_handle_item.h"
#include "wire_item.h"
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>

namespace {
/// New pixels for a picture, which may sit inside a group. The offset keeps
/// what remains of a cropped picture where it was.
class PictureEditAction : public Action {
public:
  PictureEditAction(ItemStore *store, Attachments::ItemRef picture,
                    QImage before, QPointF offsetBefore, QImage after,
                    QPointF offsetAfter)
      : store_(store), picture_(std::move(picture)), before_(std::move(before)),
        after_(std::move(after)), offsetBefore_(offsetBefore),
        offsetAfter_(offsetAfter) {}

  void undo() override { apply(before_, offsetBefore_); }
  void redo() override { apply(after_, offsetAfter_); }
  QString description() const override { return QStringLiteral("Raster Edit"); }
  std::size_t memoryCost() const override {
    return kBaseActionCost + static_cast<std::size_t>(before_.sizeInBytes()) +
           static_cast<std::size_t>(after_.sizeInBytes());
  }

private:
  void apply(const QImage &pixels, const QPointF &offset) {
    if (!store_)
      return;
    if (auto *image = dynamic_cast<QGraphicsPixmapItem *>(
            Attachments::resolve(picture_, *store_))) {
      image->setPixmap(QPixmap::fromImage(pixels));
      image->setOffset(offset);
    }
  }

  QPointer<ItemStore> store_;
  Attachments::ItemRef picture_;
  QImage before_, after_;
  QPointF offsetBefore_, offsetAfter_;
};

/// @p item and everything grouped under it.
QList<QGraphicsItem *> withDescendants(QGraphicsItem *item) {
  QList<QGraphicsItem *> all{item};
  for (int i = 0; i < all.size(); ++i)
    all.append(all.at(i)->childItems());
  return all;
}
} // namespace

void Canvas::setArea(const QPainterPath &area) {
  cancelAreaDrag();
  liftedPiece_ = ItemId();
  area_ = area;
  placeRegionBar();
  viewport()->update();
}

void Canvas::clearArea() {
  cancelAreaDrag();
  liftedPiece_ = ItemId();
  area_ = QPainterPath();
  if (regionBar_)
    regionBar_->hide();
  viewport()->update();
}

void Canvas::placeRegionBar() {
  if (!hasArea() || drawingArea_ || lift_.action) {
    if (regionBar_)
      regionBar_->hide();
    return;
  }
  if (!regionBar_) {
    regionBar_ = new RegionBar(viewport());
    connect(regionBar_, &RegionBar::triggered, this, &Canvas::runAreaCommand);
  }
  regionBar_->showBeside(mapFromScene(area_.boundingRect()).boundingRect());
}

void Canvas::scrollContentsBy(int dx, int dy) {
  QGraphicsView::scrollContentsBy(dx, dy);
  scheduleRoomUpdate();
  if (hasArea())
    placeRegionBar(); // (the scroll also dragged the bar along)
}

void Canvas::resizeEvent(QResizeEvent *event) {
  QGraphicsView::resizeEvent(event);
  scheduleRoomUpdate();
  if (findBar_ && findBar_->isVisible())
    findBar_->positionInParent();
  if (hasArea())
    placeRegionBar();
}

void Canvas::drawArea(QPainter *painter) const {
  if (!hasArea())
    return;
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(QColor(249, 115, 22, 28));
  painter->setPen(QPen(QColor(255, 255, 255, 220), 0));
  painter->drawPath(area_);
  QPen dashes(QColor(20, 20, 20), 0, Qt::CustomDashLine);
  dashes.setDashPattern({5, 4});
  painter->setBrush(Qt::NoBrush);
  painter->setPen(dashes);
  painter->drawPath(area_);
  painter->restore();
}

void Canvas::areaPress(const QPointF &scenePos) {
  finishInlineEditing();
  if (hasArea() && area_.contains(scenePos) &&
      (!imagesInArea().isEmpty() || paintInArea())) {
    lift_.pending = true; // dragging from here moves that part
    lift_.start = scenePos;
    return;
  }
  area_ = QPainterPath();
  liftedPiece_ = ItemId();
  drawingArea_ = true;
  areaPressPos_ = scenePos;
  areaPoints_ = {scenePos};
  placeRegionBar(); // hides it
  viewport()->update();
}

void Canvas::areaMove(const QPointF &scenePos,
                      Qt::KeyboardModifiers modifiers) {
  if (drawingArea_) {
    QPainterPath path;
    if (currentShape_ == FreeArea) {
      areaPoints_.append(scenePos);
      path.addPolygon(QPolygonF(areaPoints_));
      path.closeSubpath();
    } else {
      QPointF delta = scenePos - areaPressPos_;
      if (modifiers & Qt::ShiftModifier) {
        const qreal side = qMax(qAbs(delta.x()), qAbs(delta.y()));
        delta =
            QPointF(delta.x() < 0 ? -side : side, delta.y() < 0 ? -side : side);
      }
      path.addRect(QRectF(areaPressPos_, areaPressPos_ + delta).normalized());
    }
    area_ = path;
    viewport()->update();
    return;
  }

  ItemStore *store = itemStore();
  if (!store)
    return;
  if (lift_.pending) {
    const QPointF moved = mapFromScene(scenePos) - mapFromScene(lift_.start);
    if (moved.manhattanLength() < QApplication::startDragDistance())
      return;
    lift_.pending = false;
    auto undo = std::make_unique<CompositeAction>();
    // Dragging again what was just lifted only moves it: cutting it out of
    // itself would leave an empty picture behind.
    QGraphicsItem *piece =
        liftedPiece_.isValid() ? store->item(liftedPiece_) : nullptr;
    if (piece &&
        (isItemLocked(piece) || !area_.intersects(piece->sceneBoundingRect())))
      piece = nullptr;
    if (RasterLayerItem *paint = piece ? nullptr : paintInArea()) {
      piece = liftPaint(paint, *undo);
      if (!piece)
        return;
      erasePaintInArea(paint, *undo);
    } else if (!piece) {
      const QList<QGraphicsPixmapItem *> images = imagesInArea();
      if (images.isEmpty())
        return;
      QGraphicsPixmapItem *source = images.first();
      const QImage holed = RegionOps::erased(
          source->pixmap().toImage(), RegionOps::toPixels(source, area_));
      piece = liftPiece(source, *undo);
      if (!piece)
        return;
      editImagePixels(source, holed, *undo);
    }
    lift_.piece = store->idForItem(piece);
    lift_.action = std::move(undo);
    lift_.pieceStart = piece->pos();
    lift_.areaStart = area_;
    placeRegionBar(); // hides it while dragging
  }
  if (lift_.action) {
    const QPointF delta = scenePos - lift_.start;
    if (QGraphicsItem *piece = store->item(lift_.piece)) {
      piece->setPos(lift_.pieceStart + delta);
      area_ = lift_.areaStart.translated(delta);
      viewport()->update();
    }
  }
}

void Canvas::areaRelease(const QPointF &scenePos) {
  Q_UNUSED(scenePos);
  if (drawingArea_) {
    drawingArea_ = false;
    areaPoints_.clear();
    if (pageFixed_) {
      // Nothing outside the page can be cut or cropped to.
      QPainterPath page;
      page.addRect(scene_->sceneRect());
      area_ = area_.intersected(page);
    }
    const QRect seen = mapFromScene(area_.boundingRect()).boundingRect();
    if (seen.width() < 4 || seen.height() < 4) {
      clearArea(); // a click drops the selection
      return;
    }
    const QSize size = area_.boundingRect().toAlignedRect().size();
    emit statusMessage(
        tr("Selected %1×%2. Drag it to move that part, or choose an action.")
            .arg(size.width())
            .arg(size.height()));
  }
  lift_.pending = false;
  if (lift_.action) {
    ItemStore *store = itemStore();
    if (QGraphicsItem *piece = store ? store->item(lift_.piece) : nullptr) {
      if (piece->pos() != lift_.pieceStart)
        lift_.action->addAction(std::make_unique<MoveAction>(
            lift_.piece, store, lift_.pieceStart, piece->pos()));
      liftedPiece_ = lift_.piece;
    }
    if (!lift_.action->isEmpty()) {
      addAction(std::move(lift_.action));
      emit canvasModified();
    }
    lift_.action.reset();
  }
  placeRegionBar();
  viewport()->update();
}

void Canvas::cancelAreaDrag() {
  lift_.pending = false;
  if (lift_.action) {
    ItemStore *store = itemStore();
    if (QGraphicsItem *piece = store ? store->item(lift_.piece) : nullptr)
      piece->setPos(lift_.pieceStart);
    lift_.action->undo();
    area_ = lift_.areaStart;
    lift_.action.reset();
  }
  if (drawingArea_) {
    drawingArea_ = false;
    areaPoints_.clear();
    area_ = QPainterPath();
  }
}

RasterLayerItem *Canvas::paintInArea() const {
  Layer *layer = layerManager_ ? layerManager_->activeLayer() : nullptr;
  if (!layer || layer->type() != Layer::Type::Raster || layer->isLocked() ||
      !layer->isVisible() || !hasArea())
    return nullptr;
  const QList<QGraphicsItem *> items = layer->items();
  for (QGraphicsItem *item : items) {
    auto *paint = dynamic_cast<RasterLayerItem *>(item);
    if (!paint)
      continue;
    const QPainterPath local = paint->mapFromScene(area_);
    const QRect covered =
        local.boundingRect().toAlignedRect() & paint->surface().boundingRect();
    for (int y = covered.top(); y <= covered.bottom(); ++y)
      for (int x = covered.left(); x <= covered.right(); ++x)
        if (qAlpha(paint->surface().pixel(QPoint(x, y))) > 0 &&
            local.contains(QPointF(x + 0.5, y + 0.5)))
          return paint;
  }
  return nullptr;
}

QGraphicsPixmapItem *Canvas::liftPaint(RasterLayerItem *paint,
                                       CompositeAction &undo) {
  const QPainterPath local = paint->mapFromScene(area_);
  const QRect bounds =
      local.boundingRect().toAlignedRect() & paint->surface().boundingRect();
  if (bounds.isEmpty())
    return nullptr;
  QImage pixels(bounds.size(), QImage::Format_ARGB32_Premultiplied);
  pixels.fill(Qt::transparent);
  {
    QPainter painter(&pixels);
    painter.translate(-bounds.topLeft());
    painter.setClipPath(local);
    paint->surface().render(&painter, bounds);
  }
  Layer *layer = layerManager_->findLayerForItem(paint);
  QGraphicsPixmapItem *piece = addImageItem(pixels, layer);
  // Turned or mirrored as the paint is.
  const QTransform placed = paint->sceneTransform();
  piece->setTransform(
      QTransform(placed.m11(), placed.m12(), placed.m21(), placed.m22(), 0, 0));
  piece->setPos(placed.map(QPointF(bounds.topLeft())));
  layerManager_->updateLayerZOrder();
  if (auto action = prepareDrawAction(piece))
    undo.addAction(std::move(action));
  const QPointer<Canvas> self(this);
  undo.addAction(std::make_unique<CallbackAction>(
      tr("Restack"), std::function<void()>(), [self]() {
        if (self && self->layerManager_)
          self->layerManager_->updateLayerZOrder();
      }));
  return piece;
}

void Canvas::erasePaintInArea(RasterLayerItem *paint, CompositeAction &undo) {
  ItemStore *store = itemStore();
  const ItemId id = store ? store->idForItem(paint) : ItemId();
  if (!id.isValid())
    return;
  paint->surface().beginEdit();
  paint->surface().erase(paint->mapFromScene(area_));
  RasterTileDiff diff = paint->surface().endEdit();
  paint->surfaceChanged();
  if (!diff.isEmpty())
    undo.addAction(std::make_unique<PixelEditAction>(id, store, std::move(diff),
                                                     tr("Erase Area")));
}

bool Canvas::bucketFill(const QPointF &point) {
  ItemStore *store = itemStore();
  if (!store || !layerManager_)
    return false;
  Layer *active = layerManager_->activeLayer();
  const bool painting = active && active->type() == Layer::Type::Raster &&
                        !active->isLocked() && active->isVisible();

  // What is topmost under the pointer, looking past clear pixels.
  QGraphicsPixmapItem *picture = nullptr;
  const QList<QGraphicsItem *> hit = scene_->items(point);
  for (QGraphicsItem *item : hit) {
    if (item == eraserPreview_ || item == colorSelectionOverlay_ ||
        item->type() == TransformHandleItem::Type || !item->isVisible() ||
        dynamic_cast<RasterLayerItem *>(item))
      continue;
    auto *image = dynamic_cast<QGraphicsPixmapItem *>(item);
    if (!image || image->parentItem())
      return false; // a shape, stroke or text: it is recoloured
    const QPointF at = (image->mapFromScene(point) - image->offset()) *
                       image->pixmap().devicePixelRatio();
    const QImage pixels = image->pixmap().toImage();
    const QPoint pixel(qFloor(at.x()), qFloor(at.y()));
    if (!pixels.rect().contains(pixel) || qAlpha(pixels.pixel(pixel)) == 0)
      continue;
    Layer *layer = layerManager_->findLayerForItem(image);
    // Painting on top of a locked picture leaves the picture alone.
    if (!painting && (!layer || layer->isLocked()))
      return false;
    picture = image;
    break;
  }
  if (!painting && !picture)
    return false;

  // A paint layer is filled by what is seen, a picture by its own pixels.
  const QRectF page = scene_->sceneRect();
  QImage seen;
  QPoint seed;
  if (painting) {
    if (!page.contains(point) || page.width() * page.height() > 8192.0 * 8192.0)
      return false;
    seen = renderDocumentArea(page, {}).scaled(page.size().toSize());
    QImage solid(seen.size(), QImage::Format_ARGB32);
    solid.fill(Qt::white); // clear parts of the page count as one colour
    QPainter(&solid).drawImage(0, 0, seen);
    seen = solid;
    seed =
        QPoint(qFloor(point.x() - page.left()), qFloor(point.y() - page.top()));
  } else {
    seen = picture->pixmap().toImage();
    const QPointF at = (picture->mapFromScene(point) - picture->offset()) *
                       picture->pixmap().devicePixelRatio();
    seed = QPoint(qFloor(at.x()), qFloor(at.y()));
  }
  const QImage mask =
      createColorSelectionMask(seen, seed, colorSelectTolerance_, true);
  // Fit the gradient to the clicked region, including when it occupies
  // only a small part of a large photo.
  QRect filled;
  for (int y = 0; y < mask.height(); ++y) {
    const uchar *row = mask.constScanLine(y);
    int left = 0, right = mask.width() - 1;
    while (left <= right && !row[left])
      ++left;
    if (left > right)
      continue;
    while (!row[right])
      --right;
    filled |= QRect(left, y, right - left + 1, 1);
  }
  if (filled.isEmpty())
    return true;

  QImage ink(filled.size(), QImage::Format_ARGB32_Premultiplied);
  if (ink.isNull())
    return false;
  ink.fill(Qt::transparent);
  QPainter(&ink).fillRect(ink.rect(), fillBrush_);
  for (int y = 0; y < ink.height(); ++y) {
    const uchar *row = mask.constScanLine(filled.y() + y) + filled.x();
    QRgb *pixels = reinterpret_cast<QRgb *>(ink.scanLine(y));
    for (int x = 0; x < ink.width(); ++x)
      if (!row[x])
        pixels[x] = 0;
  }

  auto undo = std::make_unique<CompositeAction>();
  if (!painting) {
    QImage pixels = seen.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    pixels.setDevicePixelRatio(1); // the ink is pixel for pixel
    {
      QPainter painter(&pixels);
      painter.drawImage(filled.topLeft(), ink);
    }
    pixels.setDevicePixelRatio(picture->pixmap().devicePixelRatio());
    editImagePixels(picture, pixels, *undo);
  } else {
    RasterLayerItem *paint = nullptr;
    const QList<QGraphicsItem *> items = active->items();
    for (QGraphicsItem *item : items)
      if ((paint = dynamic_cast<RasterLayerItem *>(item)))
        break;
    if (!paint) {
      paint = new RasterLayerItem();
      active->addItem(store->registerItem(paint), store);
      layerManager_->updateLayerZOrder();
      if (auto action = prepareDrawAction(paint))
        undo->addAction(std::move(action));
    }
    // The ink is laid out as the page is; the paint may be turned.
    const QTransform toSurface = paint->sceneTransform().inverted();
    const QPointF corner = page.topLeft() + filled.topLeft();
    paint->surface().beginEdit();
    paint->surface().paint(
        toSurface.mapRect(QRectF(corner, QSizeF(filled.size())))
            .toAlignedRect(),
        [&](QPainter &painter) {
          painter.setTransform(toSurface, true);
          painter.drawImage(corner, ink);
        });
    RasterTileDiff diff = paint->surface().endEdit();
    paint->surfaceChanged();
    if (!diff.isEmpty())
      undo->addAction(std::make_unique<PixelEditAction>(
          store->idForItem(paint), store, std::move(diff), tr("Fill")));
  }
  if (!undo->isEmpty()) {
    addAction(std::move(undo));
    emit canvasModified();
  }
  return true;
}

QList<QGraphicsPixmapItem *> Canvas::imagesInArea() const {
  QList<QGraphicsPixmapItem *> images;
  if (!scene_ || !layerManager_ || !hasArea())
    return images;
  const QList<QGraphicsItem *> hits =
      scene_->items(area_.boundingRect(), Qt::IntersectsItemBoundingRect,
                    Qt::DescendingOrder);
  for (QGraphicsItem *item : hits) {
    auto *image = dynamic_cast<QGraphicsPixmapItem *>(item);
    if (!image || !image->isVisible() || image == colorSelectionOverlay_)
      continue;
    // A locked layer is off limits; a locked picture is what one crops,
    // cuts from and censors. Grouped pictures count too.
    Layer *layer = layerManager_->findLayerForItem(image->topLevelItem());
    if (!layer || layer->isLocked() || !layer->isVisible())
      continue;
    if (!RegionOps::toPixels(image, area_).isEmpty())
      images.append(image);
  }
  return images;
}

QGraphicsPixmapItem *Canvas::liftPiece(QGraphicsPixmapItem *source,
                                       CompositeAction &undo) {
  ItemStore *store = itemStore();
  if (!store || !source)
    return nullptr;
  const RegionOps::Piece cut = RegionOps::extract(
      source->pixmap().toImage(), RegionOps::toPixels(source, area_));
  if (cut.pixels.isNull())
    return nullptr;

  auto *piece = new QGraphicsPixmapItem(QPixmap::fromImage(cut.pixels));
  // Same placement as the source, so the piece lies exactly over its origin.
  piece->setOffset(source->offset() +
                   QPointF(cut.topLeft) / source->pixmap().devicePixelRatio());
  piece->setTransformationMode(Qt::SmoothTransformation);
  piece->setData(AppConstants::ItemOpacityDataKey,
                 source->data(AppConstants::ItemOpacityDataKey));
  if (source->parentItem()) {
    piece->setTransform(source->sceneTransform());
  } else {
    piece->setTransformOriginPoint(source->transformOriginPoint());
    piece->setRotation(source->rotation());
    piece->setScale(source->scale());
    piece->setTransform(source->transform());
    piece->setPos(source->pos());
  }
  piece->setFlags(QGraphicsItem::ItemIsSelectable |
                  QGraphicsItem::ItemIsMovable);

  const ItemId below = store->idForItem(source->topLevelItem());
  Layer *layer = layerManager_->findLayerForItem(below);
  if (sceneController_ && layer)
    sceneController_->addItem(piece, layer);
  else if (sceneController_)
    sceneController_->addItem(piece);
  else
    scene_->addItem(piece);
  const ItemId pieceId = store->idForItem(piece);
  const int index = layer ? layer->indexOfItem(below) + 1 : -1;
  const QPointer<Canvas> self(this);
  auto restack = [self, pieceId, index]() {
    if (!self || index < 0)
      return;
    self->moveToLayerIndex(pieceId, index);
    self->layerManager_->updateLayerZOrder();
  };
  restack();
  if (auto action = prepareDrawAction(piece))
    undo.addAction(std::move(action));
  // Redoing the draw puts it on top; this puts it back above its source.
  undo.addAction(std::make_unique<CallbackAction>(
      tr("Restack"), std::function<void()>(), restack));
  return piece;
}

bool Canvas::editImagePixels(QGraphicsPixmapItem *image, const QImage &pixels,
                             CompositeAction &undo, const QPoint &cutFrom) {
  ItemStore *store = itemStore();
  if (!store || !image)
    return false;
  const Attachments::ItemRef ref = Attachments::refTo(image, *store);
  if (!ref.isValid())
    return false;
  const QImage before = image->pixmap().toImage();
  const QPointF offsetBefore = image->offset();
  const QPointF offsetAfter =
      offsetBefore + QPointF(cutFrom) / image->pixmap().devicePixelRatio();
  image->setPixmap(QPixmap::fromImage(pixels));
  image->setOffset(offsetAfter);
  undo.addAction(std::make_unique<PictureEditAction>(
      store, ref, before, offsetBefore, pixels, offsetAfter));
  return true;
}

void Canvas::copyArea() {
  if (!hasArea() || !layerManager_)
    return;
  const QRectF bounds = area_.boundingRect();
  QImage picture = renderDocumentArea(bounds, {});
  if (picture.isNull())
    return;
  picture.convertTo(QImage::Format_ARGB32_Premultiplied);
  const qreal density = picture.width() / bounds.width();
  {
    // Outside a freehand outline the picture is transparent.
    QPainterPath outside;
    outside.addRect(QRectF(QPointF(), QSizeF(picture.size())));
    const QTransform toPixel =
        QTransform::fromTranslate(-bounds.x(), -bounds.y()) *
        QTransform::fromScale(density, density);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.fillPath(outside.subtracted(toPixel.map(area_)), Qt::black);
  }
  auto *mime = new QMimeData();
  mime->setImageData(picture);
  mime->setData(kPictureScaleMime, QByteArray::number(1.0 / density));
  QApplication::clipboard()->setMimeData(mime);
  emit statusMessage(
      tr("Copied a %1×%2 picture").arg(picture.width()).arg(picture.height()));
}

void Canvas::cropToArea() {
  ItemStore *store = itemStore();
  if (!store || !layerManager_ || !hasArea())
    return;
  QRectF page = area_.boundingRect().toAlignedRect();
  if (pageFixed_)
    page &= scene_->sceneRect();
  if (page.width() < 1 || page.height() < 1)
    return;
  QPainterPath keep;
  keep.addRect(page);

  clearTransformHandles();
  scene_->clearSelection();
  auto composite = std::make_unique<CompositeAction>();
  QList<QGraphicsItem *> items;
  for (int i = 0; i < layerManager_->layerCount(); ++i)
    if (Layer *layer = layerManager_->layer(i))
      items.append(layer->items());

  // Pixels outside the page are really removed, not just hidden: what was
  // cropped away must not travel with the saved or exported file.
  auto outsidePage = [&page](QGraphicsPixmapItem *image) {
    return !page.contains(image->sceneBoundingRect());
  };
  auto kept = [&keep](QGraphicsPixmapItem *image) {
    return RegionOps::extract(image->pixmap().toImage(),
                              RegionOps::toPixels(image, keep));
  };
  for (QGraphicsItem *item : items) {
    if (!item || item->parentItem() || item->type() == WireItem::Type)
      continue;
    auto *picture = dynamic_cast<QGraphicsPixmapItem *>(item);
    if (picture && outsidePage(picture) && kept(picture).pixels.isNull()) {
      if (auto remove = prepareDeleteAction(picture)) {
        composite->addAction(std::move(remove));
        if (sceneController_) {
          sceneController_->removeItem(picture, true);
        } else {
          scene_->removeItem(picture);
          onItemRemoved(picture);
        }
        continue;
      }
    }
    for (QGraphicsItem *part : withDescendants(item)) {
      auto *image = dynamic_cast<QGraphicsPixmapItem *>(part);
      if (!image || !outsidePage(image))
        continue;
      RegionOps::Piece rest = kept(image);
      if (rest.pixels.isNull()) { // grouped, so it stays as an empty picture
        rest.pixels = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        rest.pixels.fill(Qt::transparent);
        rest.topLeft = QPoint();
      }
      editImagePixels(image, rest.pixels, *composite, rest.topLeft);
    }
    const ItemId id = store->idForItem(item);
    if (!id.isValid())
      continue;
    if (auto *raster = dynamic_cast<RasterLayerItem *>(item)) {
      QPainterPath outside;
      outside.addRect(QRectF(raster->surface().boundingRect()));
      outside = outside.subtracted(raster->mapFromScene(keep));
      raster->surface().beginEdit();
      raster->surface().erase(outside);
      RasterTileDiff diff = raster->surface().endEdit();
      raster->surfaceChanged();
      if (!diff.isEmpty())
        composite->addAction(std::make_unique<PixelEditAction>(
            id, store, std::move(diff), tr("Crop")));
    }
    const QPointF from = item->pos();
    item->setPos(from - page.topLeft());
    if (item->pos() != from)
      composite->addAction(
          std::make_unique<MoveAction>(id, store, from, item->pos()));
  }

  const QRectF oldRect = scene_->sceneRect();
  const bool hadPage = pageFixed_;
  const QRectF newRect(QPointF(), page.size());
  const QPointer<QGraphicsScene> scene = scene_;
  auto apply = [this, scene](const QRectF &rect, bool fixed) {
    if (!scene)
      return;
    scene->setSceneRect(rect);
    pageFixed_ = fixed;
    viewport()->update();
  };
  apply(newRect, true);
  composite->addAction(std::make_unique<CallbackAction>(
      tr("Crop"), [apply, oldRect, hadPage]() { apply(oldRect, hadPage); },
      [apply, newRect]() { apply(newRect, true); }));
  addAction(std::move(composite));
  clearArea();
  showWholePage();
  emit canvasModified();
  emit statusMessage(tr("Cropped to %1×%2")
                         .arg(int(newRect.width()))
                         .arg(int(newRect.height())));
}

QImage Canvas::hiddenCopyOfArea(bool blur) const {
  if (!hasArea() || !layerManager_)
    return {};
  QList<QGraphicsItem *> drawings;
  const QList<QGraphicsItem *> all = documentItems();
  for (QGraphicsItem *item : all)
    if (item->isVisible() && !dynamic_cast<QGraphicsPixmapItem *>(item))
      drawings.append(item);
  if (drawings.isEmpty())
    return {};
  const QRectF bounds = area_.boundingRect();
  const auto inPixels = [&](const QImage &image) {
    const qreal density = image.width() / bounds.width();
    return (QTransform::fromTranslate(-bounds.x(), -bounds.y()) *
            QTransform::fromScale(density, density))
        .map(area_);
  };
  const auto trim = [&](QImage &image) {
    image.convertTo(QImage::Format_ARGB32_Premultiplied);
    QPainterPath outside;
    outside.addRect(QRectF(QPointF(), QSizeF(image.size())));
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.fillPath(outside.subtracted(inPixels(image)), Qt::black);
  };

  QImage drawn = renderDocumentArea(bounds, drawings);
  if (drawn.isNull())
    return {};
  trim(drawn);
  bool any = false;
  for (int y = 0; y < drawn.height() && !any; ++y) {
    const QRgb *row = reinterpret_cast<const QRgb *>(drawn.constScanLine(y));
    any = std::any_of(row, row + drawn.width(),
                      [](QRgb pixel) { return qAlpha(pixel) > 0; });
  }
  if (!any)
    return {};

  const QImage flat = renderDocumentArea(bounds, {});
  if (flat.isNull())
    return {};
  QImage hidden = blur ? RegionOps::blurred(flat, inPixels(flat))
                       : RegionOps::pixelated(flat, inPixels(flat));
  trim(hidden);
  return hidden;
}

void Canvas::coverArea(const QImage &cover, CompositeAction &undo) {
  if (cover.isNull() || !layerManager_)
    return;
  // Above everything: on the highest layer that takes new objects.
  Layer *layer = nullptr;
  for (int i = layerManager_->layerCount() - 1; i >= 0 && !layer; --i) {
    Layer *candidate = layerManager_->layer(i);
    if (candidate && candidate->isVisible() && !candidate->isLocked() &&
        candidate->type() != Layer::Type::Raster)
      layer = candidate;
  }
  const QRectF bounds = area_.boundingRect();
  QGraphicsPixmapItem *item = addImageItem(cover, layer);
  item->setPos(bounds.topLeft());
  item->setTransform(QTransform::fromScale(bounds.width() / cover.width(),
                                           bounds.height() / cover.height()));
  layerManager_->updateLayerZOrder();
  if (auto action = prepareDrawAction(item))
    undo.addAction(std::move(action));
  const QPointer<Canvas> self(this);
  undo.addAction(std::make_unique<CallbackAction>(
      tr("Restack"), std::function<void()>(), [self]() {
        if (self && self->layerManager_)
          self->layerManager_->updateLayerZOrder();
      }));
}

void Canvas::runAreaCommand(RegionBar::Command command) {
  if (!hasArea() || !scene_ || hasDragInProgress())
    return;
  if (command == RegionBar::Command::Cancel) {
    clearArea();
    return;
  }
  if (command == RegionBar::Command::Copy) {
    copyArea();
    return;
  }
  if (command == RegionBar::Command::Crop) {
    cropToArea();
    return;
  }

  const bool hiding = command == RegionBar::Command::Pixelate ||
                      command == RegionBar::Command::Blur;
  // Made before any picture is changed, so it is hidden only once.
  const QImage cover =
      hiding ? hiddenCopyOfArea(command == RegionBar::Command::Blur) : QImage();
  const QList<QGraphicsPixmapItem *> images = imagesInArea();
  RasterLayerItem *paint = hiding ? nullptr : paintInArea();
  if (images.isEmpty() && cover.isNull() && !paint) {
    emit statusMessage(tr("There is no picture here (or its layer is locked). "
                          "Copy and Crop work on everything."));
    return;
  }
  auto composite = std::make_unique<CompositeAction>();
  QGraphicsPixmapItem *piece = nullptr;
  switch (command) {
  case RegionBar::Command::Pixelate:
  case RegionBar::Command::Blur:
    // Every picture there, or a copy underneath would still show it all.
    for (QGraphicsPixmapItem *image : images) {
      const QImage before = image->pixmap().toImage();
      const QPainterPath region = RegionOps::toPixels(image, area_);
      editImagePixels(image,
                      command == RegionBar::Command::Blur
                          ? RegionOps::blurred(before, region)
                          : RegionOps::pixelated(before, region),
                      *composite);
    }
    coverArea(cover, *composite);
    break;
  case RegionBar::Command::Erase:
  case RegionBar::Command::CutOut:
  case RegionBar::Command::Duplicate: {
    if (paint) {
      if (command != RegionBar::Command::Erase)
        piece = liftPaint(paint, *composite);
      if (command != RegionBar::Command::Duplicate)
        erasePaintInArea(paint, *composite);
      break;
    }
    QGraphicsPixmapItem *source = images.first();
    const QImage holed = RegionOps::erased(source->pixmap().toImage(),
                                           RegionOps::toPixels(source, area_));
    if (command != RegionBar::Command::Erase)
      piece = liftPiece(source, *composite);
    if (command != RegionBar::Command::Duplicate)
      editImagePixels(source, holed, *composite);
    break;
  }
  default:
    return;
  }
  if (piece && command == RegionBar::Command::Duplicate) {
    ItemStore *store = itemStore();
    const QPointF from = piece->pos();
    piece->setPos(from + QPointF(20, 20) / currentZoom_);
    composite->addAction(std::make_unique<MoveAction>(
        store->idForItem(piece), store, from, piece->pos()));
  }
  if (composite->isEmpty())
    return;
  addAction(std::move(composite));
  emit canvasModified();
  clearArea();
  if (!cover.isNull())
    emit statusMessage(tr("Covered what is drawn there. The originals are "
                          "still underneath in a saved project; share an "
                          "exported picture."));
  if (piece) {
    // The new object is ready to be moved and resized.
    emit selectionToolRequested();
    setShape("Selection");
    scene_->clearSelection();
    piece->setSelected(true);
    updateTransformHandles();
  }
}
