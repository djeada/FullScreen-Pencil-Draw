/**
 * @file text_on_path_item.cpp
 * @brief Implementation of TextOnPathItem.
 */
#include "text_on_path_item.h"
#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QInputDialog>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPointer>
#include <QTextBoundaryFinder>
#include <QtMath>

TextOnPathItem::TextOnPathItem(QGraphicsItem *parent)
    : QGraphicsObject(parent), textColor_(Qt::black), font_("Arial", 14) {
  setFlags(QGraphicsItem::ItemIsSelectable | QGraphicsItem::ItemIsMovable);
}

TextOnPathItem::~TextOnPathItem() = default;

QRectF TextOnPathItem::boundingRect() const { return cachedBounds_; }

QPainterPath TextOnPathItem::shape() const {
  // Only the band of lettering is clickable and erasable. The default (the
  // whole bounding box) swallowed clicks and eraser strokes over the empty
  // canvas inside a curve.
  QPainterPath line = path_;
  const QList<GlyphPlacement> glyphs = glyphPlacements();
  qreal textLength = 0.0;
  for (const GlyphPlacement &g : glyphs)
    textLength += g.width;
  if (!glyphs.isEmpty() && textLength > path_.length())
    line.lineTo(glyphs.constLast().position);
  QPainterPathStroker stroker;
  stroker.setWidth(QFontMetricsF(font_).height() * 1.2);
  return stroker.createStroke(line);
}

void TextOnPathItem::paint(QPainter *painter,
                           const QStyleOptionGraphicsItem * /*option*/,
                           QWidget * /*widget*/) {
  if (text_.isEmpty() || path_.isEmpty())
    return;

  painter->setFont(font_);
  painter->setPen(textColor_);
  const QFontMetricsF fm(font_);
  for (const GlyphPlacement &g : glyphPlacements()) {
    painter->save();
    painter->translate(g.position);
    painter->rotate(-g.angle);
    painter->drawText(QPointF(-g.width / 2.0, fm.ascent() / 2.0), g.character);
    painter->restore();
  }
}

QList<TextOnPathItem::GlyphPlacement> TextOnPathItem::glyphPlacements() const {
  QList<GlyphPlacement> glyphs;
  if (text_.isEmpty() || path_.isEmpty())
    return glyphs;
  const QFontMetricsF fm(font_);
  const qreal totalLen = path_.length();
  qreal pos = 0.0;
  // Walk graphemes, not UTF-16 units: emoji and accented letters are made
  // of several and came out as garbage boxes when split.
  QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text_);
  for (qsizetype start = 0, end = finder.toNextBoundary(); end != -1;
       start = end, end = finder.toNextBoundary()) {
    const QString character = text_.mid(start, end - start);
    const qreal charWidth = fm.horizontalAdvance(character);
    const qreal mid = pos + charWidth / 2.0;
    // pointAtPercent() takes a curve *parameter*, not a length fraction; on
    // curved paths the two differ a lot and letters piled up or spread
    // out. Convert the arc length explicitly.
    const qreal pct = path_.percentAtLength(qMin(mid, totalLen));
    QPointF position = path_.pointAtPercent(pct);
    const qreal angle = path_.angleAtPercent(pct);
    if (mid > totalLen) {
      // Text longer than the path carries straight on past its end rather
      // than silently disappearing.
      const qreal radians = qDegreesToRadians(angle);
      position += QPointF(qCos(radians), -qSin(radians)) * (mid - totalLen);
    }
    glyphs.append({character, position, angle, charWidth});
    pos += charWidth;
  }
  return glyphs;
}

void TextOnPathItem::setPath(const QPainterPath &path) {
  path_ = path;
  rebuildLayout();
}

void TextOnPathItem::setText(const QString &text) {
  if (text_ == text)
    return;
  text_ = text;
  rebuildLayout();
  emit textChanged();
}

void TextOnPathItem::setTextColor(const QColor &color) {
  textColor_ = color;
  update();
}

void TextOnPathItem::setFont(const QFont &font) {
  font_ = font;
  rebuildLayout();
}

void TextOnPathItem::mouseDoubleClickEvent(
    QGraphicsSceneMouseEvent * /*event*/) {
  // The dialog runs a nested event loop, during which this item can be
  // deleted (undo, layer removal, document close) – guard `this` and parent
  // the dialog to the view so it centres and stays modal to the window.
  QPointer<TextOnPathItem> guard(this);
  QWidget *dialogParent = nullptr;
  if (scene() && !scene()->views().isEmpty()) {
    dialogParent = scene()->views().constFirst();
  }

  bool ok = false;
  QString newText =
      QInputDialog::getText(dialogParent, "Edit Text on Path",
                            "Text:", QLineEdit::Normal, text_, &ok);
  if (!guard) {
    return;
  }
  if (ok && !newText.isEmpty() && newText != text_) {
    const QString oldText = text_;
    setText(newText);
    emit textEdited(oldText, newText);
  }
}

void TextOnPathItem::rebuildLayout() {
  prepareGeometryChange();
  if (path_.isEmpty()) {
    cachedBounds_ = QRectF();
    update();
    return;
  }

  QFontMetricsF fm(font_);
  qreal margin = fm.height();
  QRectF bounds = path_.boundingRect();
  for (const GlyphPlacement &g : glyphPlacements())
    bounds |= QRectF(g.position, QSizeF(0.1, 0.1)); // overflowing letters
  cachedBounds_ = bounds.adjusted(-margin, -margin, margin, margin);
  update();
}
