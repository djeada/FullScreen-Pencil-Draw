/**
 * @file scene_utils.h
 * @brief Small things about QGraphicsScene that are easy to get wrong.
 */
#ifndef SCENE_UTILS_H
#define SCENE_UTILS_H

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QPainter>

/// Add @p item to @p scene, selected only if it was. Qt calls every member of
/// a selected group selected, so adding such a group put each member (and the
/// parts of those) into the selection as objects of their own.
inline void addToScene(QGraphicsScene *scene, QGraphicsItem *item) {
  const bool selected = item->isSelected();
  item->setSelected(false);
  scene->addItem(item);
  item->setSelected(selected);
}

/// How a painter is mirrored: 0 not at all, 1 left to right, 2 top to bottom.
inline int mirrorOf(const QPainter &painter) {
  const QTransform world = painter.worldTransform();
  if (world.determinant() >= 0)
    return 0;
  return world.m22() < 0 && world.m11() >= 0 ? 2 : 1;
}

/// Undo that mirroring about @p about, so that writing inside a mirrored
/// object moves with it but never reads backwards.
inline void unmirror(QPainter &painter, int mirror, const QPointF &about) {
  if (!mirror)
    return;
  painter.translate(about);
  painter.scale(mirror == 1 ? -1 : 1, mirror == 2 ? -1 : 1);
  painter.translate(-about);
}

#endif // SCENE_UTILS_H
