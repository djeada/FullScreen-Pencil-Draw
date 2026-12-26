/**
 * @file sketch_look.h
 * @brief Shapes and lines that look drawn by hand.
 *
 * The item stays what it is: its geometry, its label and the arrows on it
 * work as ever, and it is resized, recoloured and saved like any other. Only
 * its lines are painted the way a hand draws them. The strokes follow from a
 * number kept with the item, so they are the same each time it is painted,
 * copied or loaded.
 */
#ifndef SKETCH_LOOK_H
#define SKETCH_LOOK_H

#include <QList>
#include <QPolygonF>

class QGraphicsItem;
class QPainter;

namespace SketchLook {

/// Rectangles, whole ellipses, polygons and straight lines; so also the two
/// parts of an arrow.
bool suits(const QGraphicsItem *item);

/// The number the strokes of @p item follow from; 0 if it is drawn with a
/// ruler.
quint32 seedOf(const QGraphicsItem *item);
/// Draw @p item by hand, or with a ruler again if @p seed is 0.
void set(QGraphicsItem *item, quint32 seed);
/// A number for an item that gets the look: by where it is, so the same
/// drawing made twice looks the same.
quint32 seedFor(const QGraphicsItem *item);

/// What the pencil does, in item coordinates.
struct Strokes {
  QPolygonF area;           ///< filled with the brush, if it is not hatched
  QList<QPolygonF> shading; ///< the lines of a hatched brush
  QList<QPolygonF> outline;
  qreal length() const; ///< of all lines together
};
/// Exact lines for an item without the look.
Strokes strokesOf(const QGraphicsItem *item);

/// Paint @p item in its own coordinates. With @p done below 1 it is still
/// being drawn: first its outline, then what is inside.
void paint(QPainter *painter, const QGraphicsItem *item, qreal done = 1);
/// The dashed frame of a selected shape.
void paintSelection(QPainter *painter, const QGraphicsItem *item);

/// The first @p length of @p line.
QPolygonF beginningOf(const QPolygonF &line, qreal length);
qreal lengthOf(const QPolygonF &line);

} // namespace SketchLook

#endif // SKETCH_LOOK_H
