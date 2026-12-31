/**
 * @file animation_exporter.h
 * @brief A video in which a drawing draws itself.
 */
#ifndef ANIMATION_EXPORTER_H
#define ANIMATION_EXPORTER_H

#include "document_exporter.h"
#include <QHash>
#include <QList>
#include <QRectF>
#include <QSize>

/// Objects that are drawn one after the other, in the time from start on.
struct AnimationStep {
  QList<QGraphicsItem *> items;
  qreal start = 0;   ///< in seconds
  qreal seconds = 0; ///< for all of them together
};

class AnimationExporter {
public:
  /// @p area of the document, in scene coordinates, fills the picture.
  AnimationExporter(const DocumentExporter &document, const QRectF &area,
                    const QSize &size);

  /// Objects in none of the steps are there from the beginning.
  void setSteps(const QList<AnimationStep> &steps);

  /// How long the pencil takes for @p items when nobody says.
  static qreal secondsFor(const QList<QGraphicsItem *> &items);

  /// The drawing at @p time: on white, or with @p keepAlpha as transparent as
  /// the document is.
  QImage frameAt(qreal time, bool keepAlpha = false) const;

  /// The video program; empty if it is not installed.
  static QString encoder();
  static bool canWrite(const QString &fileName); ///< .mp4, .webm or .gif
  /// @p seconds long, with @p framesPerSecond. Replaces the file. A .webm keeps
  /// a see-through page; the other formats are on white and say so.
  ExportResult write(const QString &fileName, int framesPerSecond,
                     qreal seconds) const;

private:
  struct Turn {
    qreal start, end;
  };
  qreal progressOf(const QGraphicsItem *item, qreal time) const;
  bool changesBetween(qreal from, qreal to) const;

  DocumentExporter document_;
  QRectF area_;
  QSize size_;
  QHash<const QGraphicsItem *, Turn> turns_;
};

#endif // ANIMATION_EXPORTER_H
