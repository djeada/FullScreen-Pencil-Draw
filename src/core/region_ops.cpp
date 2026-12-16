/**
 * @file region_ops.cpp
 * @brief Pixel work on a selected area of an image object.
 */
#include "region_ops.h"
#include "image_filters.h"
#include <QGraphicsPixmapItem>
#include <QPainter>

namespace RegionOps {

namespace {

/// A copy to paint on, in plain pixel coordinates (restore the device pixel
/// ratio of the original when done).
QImage editable(const QImage &source) {
  QImage copy = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  copy.setDevicePixelRatio(1.0);
  return copy;
}

QRect pixelBounds(const QImage &source, const QPainterPath &region) {
  return region.boundingRect().toAlignedRect() & source.rect();
}

/// Replace the region of @p source with @p patch, which covers @p at.
QImage patched(const QImage &source, const QPainterPath &region,
               const QImage &patch, const QPoint &at) {
  QImage result = editable(source);
  QPainter painter(&result);
  painter.setClipPath(region);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.drawImage(at, patch);
  painter.end();
  result.setDevicePixelRatio(source.devicePixelRatio());
  return result;
}

} // namespace

QPainterPath toPixels(const QGraphicsPixmapItem *item,
                      const QPainterPath &sceneRegion) {
  if (!item || item->pixmap().isNull())
    return {};
  bool invertible = false;
  QTransform toPixel = item->sceneTransform().inverted(&invertible);
  if (!invertible)
    return {};
  const qreal dpr = item->pixmap().devicePixelRatio();
  toPixel *=
      QTransform::fromTranslate(-item->offset().x(), -item->offset().y());
  toPixel *= QTransform::fromScale(dpr, dpr);

  QPainterPath image;
  image.addRect(QRectF(QPointF(), QSizeF(item->pixmap().size())));
  return toPixel.map(sceneRegion).intersected(image);
}

Piece extract(const QImage &source, const QPainterPath &region) {
  Piece piece;
  const QRect bounds = pixelBounds(source, region);
  if (bounds.isEmpty())
    return piece;
  piece.topLeft = bounds.topLeft();
  piece.pixels = QImage(bounds.size(), QImage::Format_ARGB32_Premultiplied);
  piece.pixels.fill(Qt::transparent);
  QPainter painter(&piece.pixels);
  painter.setClipPath(region.translated(-bounds.topLeft()));
  painter.drawImage(QRect(QPoint(), bounds.size()), source, bounds);
  painter.end();
  piece.pixels.setDevicePixelRatio(source.devicePixelRatio());
  return piece;
}

QImage erased(const QImage &source, const QPainterPath &region) {
  QImage result = editable(source);
  QPainter painter(&result);
  painter.setCompositionMode(QPainter::CompositionMode_Clear);
  painter.fillPath(region, Qt::black);
  painter.end();
  result.setDevicePixelRatio(source.devicePixelRatio());
  return result;
}

QImage pixelated(const QImage &source, const QPainterPath &region) {
  const QRect bounds = pixelBounds(source, region);
  if (bounds.isEmpty())
    return source;
  // Coarse enough that text the size of the selection cannot be read back.
  const int block = qBound(8, qMin(bounds.width(), bounds.height()) / 4, 64);
  const QImage part = editable(source).copy(bounds);
  const QImage small = part.scaled(
      qMax(1, bounds.width() / block), qMax(1, bounds.height() / block),
      Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  return patched(source, region,
                 small.scaled(bounds.size(), Qt::IgnoreAspectRatio,
                              Qt::FastTransformation),
                 bounds.topLeft());
}

QImage blurred(const QImage &source, const QPainterPath &region) {
  const QRect bounds = pixelBounds(source, region);
  if (bounds.isEmpty())
    return source;
  const int radius = qBound(4, qMin(bounds.width(), bounds.height()) / 10, 40);
  QImage part = editable(source).copy(bounds);
  // Two passes of the box blur come close to a Gaussian one.
  part = ImageFilters::blur(ImageFilters::blur(part, radius), radius);
  return patched(source, region, part, bounds.topLeft());
}

} // namespace RegionOps
