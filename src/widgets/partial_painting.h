/**
 * @file partial_painting.h
 * @brief Objects as they look while they are being drawn.
 */
#ifndef PARTIAL_PAINTING_H
#define PARTIAL_PAINTING_H

#include <QTransform>

class QGraphicsItem;
class QPainter;

/// How long @p item takes to draw: the way of the pencil, in scene units.
/// Writing counts for more than its length, being slower.
qreal inkOf(const QGraphicsItem *item);

/**
 * @brief Paint @p item with its children when only @p done of it (from 0 to
 *        1) has been drawn.
 *
 * Lines and outlines are followed from their beginning, text is written line
 * by line, and what has no lines (pictures, symbols) fades in.
 * @param baseTransform As for paintItemTree().
 */
void paintItemPartly(QPainter *painter, QGraphicsItem *item,
                     const QTransform &baseTransform, qreal done);

#endif // PARTIAL_PAINTING_H
