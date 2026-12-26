/**
 * @file latex_text_item.h
 * @brief Custom graphics item for LaTeX-enabled text with inline editing.
 *
 * This class provides an editable text item that can render LaTeX
 * expressions enclosed by $...$ delimiters. Features inline text editing
 * with a visible text rectangle and real-time LaTeX preview.
 */
#ifndef LATEX_TEXT_ITEM_H
#define LATEX_TEXT_ITEM_H

#include <QFont>
#include <QGraphicsObject>
#include <QGraphicsProxyWidget>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>
#include <QTextDocument>
#include <QTextEdit>
#include <memory>

class QFocusEvent;

/**
 * @brief Inline text editor for LaTeX input with real-time preview hint.
 */
class LatexTextEdit : public QTextEdit {
  Q_OBJECT

public:
  explicit LatexTextEdit(QWidget *parent = nullptr);

  /// Type in the font the item will render with.
  void setItemFont(const QFont &font);

signals:
  void editingFinished();
  void editingCancelled();

protected:
  void focusOutEvent(QFocusEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  QString baseStyleSheet_;
};

/**
 * @brief A graphics item that supports inline text editing with LaTeX
 * rendering.
 *
 * When the text contains expressions enclosed by $...$, they are rendered
 * as mathematical formulas using Unicode symbols. The item supports:
 * - Inline text editing with visible text rectangle
 * - LaTeX rendering when focus is lost (clicking outside)
 * - Double-clicking to re-edit existing text
 * - Real-time LaTeX syntax hints
 * - Selection and movement like other graphics items
 */
class LatexTextItem : public QGraphicsObject {
  Q_OBJECT

public:
  /**
   * @brief Construct a new LatexTextItem.
   * @param parent Parent graphics item (optional)
   */
  explicit LatexTextItem(QGraphicsItem *parent = nullptr);
  ~LatexTextItem() override;

  /**
   * @brief Get the bounding rectangle of the item.
   * @return The bounding rectangle
   */
  QRectF boundingRect() const override;

  /**
   * @brief Paint the item.
   * @param painter The painter to use
   * @param option Style options
   * @param widget The widget being painted on
   */
  void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
             QWidget *widget) override;

  /**
   * @brief Get the raw text content.
   * @return The text content
   */
  QString text() const { return text_; }

  /**
   * @brief Middle of the text as drawn, in item coordinates. (The content is
   * painted inset by the padding, off the middle of boundingRect().)
   */
  QPointF visibleCentre() const {
    return contentRect_.center() + QPointF(PADDING, PADDING);
  }
  /// Where the words are painted, in item coordinates.
  QRectF visibleRect() const {
    return contentRect_.translated(PADDING, PADDING);
  }

  /// Where each line of the writing is painted, in item coordinates.
  QList<QRectF> lineRects() const;

  /**
   * @brief Set the text content.
   * @param text The new text content
   */
  void setText(const QString &text);

  /**
   * @brief Get the text color.
   * @return The text color
   */
  QColor textColor() const { return textColor_; }

  /**
   * @brief Set the text color.
   * @param color The new text color
   */
  void setTextColor(const QColor &color);

  /**
   * @brief Get the font.
   * @return The font
   */
  QFont font() const { return font_; }

  /**
   * @brief Set the font.
   * @param font The new font
   */
  void setFont(const QFont &font);

  /// Break lines longer than @p width at spaces and centre them, as a label
  /// inside a shape does. 0: lines are kept as typed. Formulas don't wrap.
  void setWrapWidth(qreal width);
  qreal wrapWidth() const { return wrapWidth_; }

  /**
   * @brief Keep a point of the item fixed through the next re-layout.
   * @param fraction Point within boundingRect() as fractions of its size
   *        (e.g. (1, 1) = bottom-right corner).
   * @param scenePoint Where that point must stay in scene coordinates.
   *
   * Rendering may finish asynchronously (KaTeX), so the new size - and the
   * position correction - is only known once the render completes.
   */
  void keepAnchorOnNextLayout(const QPointF &fraction,
                              const QPointF &scenePoint);

  /**
   * @brief Start inline editing mode with text rectangle.
   */
  void startEditing();

  /**
   * @brief Finish editing and render the LaTeX content.
   */
  void finishEditing();

  /**
   * @brief Check if currently in editing mode.
   * @return true if editing
   */
  bool isEditing() const { return isEditing_; }

  /**
   * @brief Check if the text contains LaTeX expressions.
   * @return true if LaTeX is present
   */
  bool hasLatex() const;

signals:
  /**
   * @brief Emitted when editing is finished.
   */
  void editingFinished();

  /**
   * @brief Emitted when editing was aborted (Escape) without committing.
   *
   * Owners use this to discard items that were never given any content.
   */
  void editingCancelled();

  /**
   * @brief Emitted when the text content changes.
   */
  void textChanged();

protected:
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;
  QVariant itemChange(GraphicsItemChange change,
                      const QVariant &value) override;

private slots:
  void onEditingFinished();
  void onEditingCancelled();
#ifdef HAVE_QT_WEBENGINE
  void onKatexRenderComplete(quintptr requestId, const QPixmap &pixmap,
                             bool success);
#endif

private:
  /**
   * @brief Render the text content (including LaTeX if present).
   */
  void renderContent();

  /// Lay the text out as rich text (math approximated with Unicode), for
  /// everything KaTeX does not render.
  void layoutDocument();
  void drawDocument(QPainter *painter) const;
  /// Fit the inline editor to what has been typed.
  void resizeEditor();

  /**
   * @brief Convert a LaTeX expression to Unicode/HTML representation.
   * @param latex The LaTeX expression (without $ delimiters)
   * @return HTML-formatted text
   */
  QString latexToHtml(const QString &latex);

  QString text_;
  QColor textColor_;
  QFont font_;
  qreal wrapWidth_ = 0;
  QPixmap renderedContent_; // KaTeX result; null while fallbackDoc_ is used
  std::unique_ptr<QTextDocument> fallbackDoc_;
  bool documentHasMath_ = false;
  qreal renderedPointSize_ = 0; // KaTeX font size of renderedContent_ (0: n/a)
  QRectF contentRect_;
  bool isEditing_;

  // Inline editing widgets
  QGraphicsProxyWidget *proxyWidget_;
  LatexTextEdit *textEdit_;
  /// Take the editor out of the scene and dispose of it.
  void closeEditor();

#ifdef HAVE_QT_WEBENGINE
  // KaTeX async rendering
  quintptr pendingRenderId_;
  bool katexConnected_;
  qreal pendingPointSize_ = 0; // font size of the in-flight KaTeX render
#endif

  // Point kept fixed through the next re-layout (keepAnchorOnNextLayout)
  bool hasPendingAnchor_ = false;
  QPointF anchorFraction_;
  QPointF anchorScenePoint_;
  void applyPendingAnchor(bool consume = true);

  // Layout constants for refined visual appearance
  static constexpr int MIN_WIDTH = 120;
  static constexpr int MIN_HEIGHT = 28;
  static constexpr int PADDING = 10;
};

#endif // LATEX_TEXT_ITEM_H
