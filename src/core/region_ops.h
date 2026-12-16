/**
 * @file region_ops.h
 * @brief Pixel work on a selected area of an image object.
 *
 * Regions are given in scene coordinates, so moved, scaled and rotated images
 * all behave the same.
 */
#ifndef REGION_OPS_H
#define REGION_OPS_H

#include <QImage>
#include <QPainterPath>
#include <QPoint>

class QGraphicsPixmapItem;

namespace RegionOps {

/// @p sceneRegion in the pixel coordinates of @p item's pixmap, limited to it.
/// Empty if the region misses the image.
QPainterPath toPixels(const QGraphicsPixmapItem *item,
                      const QPainterPath &sceneRegion);

struct Piece {
  QImage pixels;  ///< transparent outside the region
  QPoint topLeft; ///< position in the source image
};

/// The part of @p source inside @p region (pixel coordinates).
Piece extract(const QImage &source, const QPainterPath &region);

/// @p source with the region made transparent.
QImage erased(const QImage &source, const QPainterPath &region);

/// @p source with the region turned into coarse blocks (to hide details).
QImage pixelated(const QImage &source, const QPainterPath &region);

/// @p source with the region blurred.
QImage blurred(const QImage &source, const QPainterPath &region);

} // namespace RegionOps

#endif // REGION_OPS_H
