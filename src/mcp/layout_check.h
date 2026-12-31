/**
 * @file layout_check.h
 * @brief What makes a drawing look untidy: words on words, across edges and
 *        lines, or off the page.
 */
#ifndef LAYOUT_CHECK_H
#define LAYOUT_CHECK_H

#include <QRectF>
#include <QStringList>
#include <functional>

class QGraphicsItem;
class LatexTextItem;

namespace LayoutCheck {

/**
 * The faults that involve any of @p changed or their labels, one sentence
 * each. @p items are all the objects of the drawing, @p page is empty if it
 * has none, and @p nameOf says what an assistant knows an object as.
 */
QStringList problems(const QList<QGraphicsItem *> &items,
                     const QList<QGraphicsItem *> &changed, const QRectF &page,
                     const std::function<QString(QGraphicsItem *)> &nameOf);

/**
 * @p box of a "rectangle", "ellipse" or "diamond", made larger about its
 * middle if @p words would not lie inside the shape. @p words is a probe: it
 * is wrapped and moved.
 */
QRectF roomFor(const QString &type, const QRectF &box, LatexTextItem &words);

} // namespace LayoutCheck

#endif // LAYOUT_CHECK_H
