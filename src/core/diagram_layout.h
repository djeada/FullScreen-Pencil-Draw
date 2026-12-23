/**
 * @file diagram_layout.h
 * @brief Where to put the boxes of a diagram so that its arrows read well.
 */
#ifndef DIAGRAM_LAYOUT_H
#define DIAGRAM_LAYOUT_H

#include <QList>
#include <QPointF>
#include <QSizeF>

/**
 * Layered layout: every arrow runs from one row of boxes to a later one, the
 * boxes in a row are ordered so that few arrows cross, and boxes that are
 * joined line up. The same input always gives the same result.
 */
namespace DiagramLayout {

/// Which way the arrows run.
enum class Direction { Down, Right, Up, Left };

struct Node {
  QSizeF size;
  /// Where the box is now, if that should decide the order within a row.
  QPointF hint;
};

struct Edge {
  int from = -1, to = -1; ///< indexes into the nodes
  QSizeF label;           ///< size of the text on the arrow, if any
};

struct Options {
  Direction direction = Direction::Down;
  qreal nodeGap = 50;  ///< between boxes in one row
  qreal layerGap = 80; ///< between rows, for the arrows
  bool useHints = false;
};

/// The centre of every node; the drawing starts at (0, 0). Edges that name no
/// node, or lead back to the same one, are ignored.
QList<QPointF> place(const QList<Node> &nodes, const QList<Edge> &edges,
                     const Options &options = Options());

} // namespace DiagramLayout

#endif // DIAGRAM_LAYOUT_H
