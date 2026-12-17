/**
 * @file mermaid_text_item.cpp
 * @brief Implementation of Mermaid diagram graphics item with inline editing.
 */
#include "mermaid_text_item.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDateTime>
#include <QFocusEvent>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPainter>
#include <QPalette>
#include <QStyleOptionGraphicsItem>
#include <QTextDocument>
#include <atomic>

#ifdef HAVE_QT_WEBENGINE
#include "../core/mermaid_renderer.h"
#endif

// ============================================================================
// MermaidTextEdit Implementation
// ============================================================================

MermaidTextEdit::MermaidTextEdit(QWidget *parent) : QTextEdit(parent) {
  setAcceptRichText(false);
  setLineWrapMode(QTextEdit::NoWrap);
  QFont mono("Monospace", 10);
  mono.setStyleHint(QFont::Monospace);
  setFont(mono);
  // Same look as the text editor; the example in the placeholder used the
  // theme's dim placeholder colour and was nearly invisible on dark.
  setStyleSheet("QTextEdit {"
                "  background-color: #1a1a24;"
                "  color: #e0e6f4;"
                "  border: 1px solid #6b8cce;"
                "  border-radius: 8px;"
                "  padding: 8px 10px;"
                "  selection-background-color: #3d4f6f;"
                "}");
  QPalette pal = palette();
  pal.setColor(QPalette::PlaceholderText, QColor(0x9a, 0xa4, 0xb8));
  setPalette(pal);
  setPlaceholderText(
      "Enter Mermaid diagram code...\nExample:\ngraph TD\n    A[Start] --> "
      "B{Decision}\n    B -->|Yes| C[OK]\n    B -->|No| D[End]");
}

void MermaidTextEdit::focusOutEvent(QFocusEvent *event) {
  QTextEdit::focusOutEvent(event);
  // Popups, the menu bar, dialogs and switching to another application (to
  // copy some diagram code, say) leave the editor open.
  if (event->reason() != Qt::PopupFocusReason &&
      event->reason() != Qt::MenuBarFocusReason &&
      event->reason() != Qt::ActiveWindowFocusReason) {
    emit editingFinished();
  }
}

void MermaidTextEdit::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    emit editingCancelled();
    return;
  }
  // Ctrl+Enter to finish editing
  if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
      (event->modifiers() & Qt::ControlModifier)) {
    emit editingFinished();
    return;
  }
  QTextEdit::keyPressEvent(event);
}

// ============================================================================
// MermaidTextItem Implementation
// ============================================================================

MermaidTextItem::MermaidTextItem(QGraphicsItem *parent)
    : QGraphicsObject(parent), theme_("default"), isEditing_(false),
      proxyWidget_(nullptr), textEdit_(nullptr)
#ifdef HAVE_QT_WEBENGINE
      ,
      pendingRenderId_(0), mermaidConnected_(false)
#endif
{
  setFlags(ItemIsSelectable | ItemIsMovable | ItemSendsGeometryChanges);
  setAcceptHoverEvents(true);

  // Initialize with default size
  contentRect_ = QRectF(0, 0, MIN_WIDTH, MIN_HEIGHT);
}

MermaidTextItem::~MermaidTextItem() {
  if (textEdit_) {
    textEdit_->deleteLater();
    textEdit_ = nullptr;
  }
}

QRectF MermaidTextItem::boundingRect() const {
  if (isEditing_ && proxyWidget_) {
    return proxyWidget_->boundingRect();
  }
  return contentRect_;
}

void MermaidTextItem::paint(QPainter *painter,
                            const QStyleOptionGraphicsItem *option,
                            QWidget * /*widget*/) {
  if (isEditing_) {
    // The proxy widget handles painting during editing
    return;
  }

  // Draw the rendered content
  if (!renderedContent_.isNull()) {
    painter->drawPixmap(contentRect_.topLeft(), renderedContent_);
  } else {
    // Draw placeholder when no content
    painter->setPen(QPen(Qt::gray, 1, Qt::DashLine));
    painter->setBrush(QColor(240, 240, 240));
    painter->drawRect(contentRect_);

    painter->setPen(Qt::darkGray);
    QFont font("Arial", 12);
    painter->setFont(font);
    painter->drawText(contentRect_, Qt::AlignCenter,
                      "Mermaid Diagram\n(double-click to edit)");
  }

  // Draw selection highlight
  if (option && (option->state & QStyle::State_Selected)) {
    painter->setPen(QPen(Qt::blue, 2, Qt::DashLine));
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(contentRect_.adjusted(-2, -2, 2, 2));
  }
}

void MermaidTextItem::setMermaidCode(const QString &code) {
  if (mermaidCode_ != code) {
    mermaidCode_ = code;
    renderContent();
    emit codeChanged();
  }
}

void MermaidTextItem::setTheme(const QString &theme) {
  if (theme_ != theme) {
    theme_ = theme;
    if (!mermaidCode_.isEmpty()) {
      renderContent();
    }
  }
}

void MermaidTextItem::startEditing() {
  if (isEditing_) {
    return;
  }

  isEditing_ = true;
  prepareGeometryChange();

  // Create the text editor if needed
  if (!textEdit_) {
    textEdit_ = new MermaidTextEdit();
    connect(textEdit_, &MermaidTextEdit::editingFinished, this,
            &MermaidTextItem::onEditingFinished);
    connect(textEdit_, &MermaidTextEdit::editingCancelled, this,
            &MermaidTextItem::onEditingCancelled);
  }

  // Set up the editor
  textEdit_->setPlainText(mermaidCode_);
  textEdit_->setMinimumSize(EDIT_MIN_WIDTH, EDIT_MIN_HEIGHT);
  textEdit_->resize(
      qMax(EDIT_MIN_WIDTH, static_cast<int>(contentRect_.width())),
      qMax(EDIT_MIN_HEIGHT, static_cast<int>(contentRect_.height())));

  // Create proxy widget if needed
  if (!proxyWidget_) {
    proxyWidget_ = new QGraphicsProxyWidget(this);
  }
  proxyWidget_->setWidget(textEdit_);
  proxyWidget_->setPos(0, 0);
  proxyWidget_->show();

  // Focus the editor
  textEdit_->setFocus();
  textEdit_->selectAll();

  update();
}

void MermaidTextItem::finishEditing() {
  if (!isEditing_) {
    return;
  }

  isEditing_ = false;
  prepareGeometryChange();

  // Get the text from the editor
  const QString previousCode = mermaidCode_;
  if (textEdit_) {
    mermaidCode_ = textEdit_->toPlainText();
  }

  closeEditor();

  // Render the content
  renderContent();

  emit editingFinished();
  // Like LatexTextItem::textChanged: re-edited diagrams mark the document
  // modified.
  if (mermaidCode_ != previousCode)
    emit codeChanged();
  update();
}

void MermaidTextItem::closeEditor() {
  // A hidden editor would still count towards the bounds of a group holding
  // the item, and be selected, grouped and copied along with it.
  if (!proxyWidget_)
    return;
  QGraphicsProxyWidget *proxy = proxyWidget_;
  proxyWidget_ = nullptr;
  textEdit_ = nullptr;
  proxy->hide();
  proxy->setEnabled(false);
  if (proxy->scene())
    proxy->scene()->removeItem(proxy);
  else
    proxy->setParentItem(nullptr);
  proxy->deleteLater(); // with its widget; possibly inside its key event
}

void MermaidTextItem::onEditingFinished() { finishEditing(); }

void MermaidTextItem::onEditingCancelled() {
  // Like LatexTextItem: Esc keeps what was typed into a brand-new diagram
  // instead of deleting it.
  if (mermaidCode_.isEmpty() && textEdit_ &&
      !textEdit_->toPlainText().trimmed().isEmpty()) {
    finishEditing();
    return;
  }
  // Cancel editing without saving changes
  isEditing_ = false;
  prepareGeometryChange();
  closeEditor();
  update();
  // Owners clean up items whose edit was aborted before any content was
  // committed (prevents invisible empty items from lingering in the scene).
  emit editingCancelled();
}

void MermaidTextItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) {
  if (!isEditing_) {
    startEditing();
    event->accept();
  } else {
    QGraphicsObject::mouseDoubleClickEvent(event);
  }
}

QVariant MermaidTextItem::itemChange(GraphicsItemChange change,
                                     const QVariant &value) {
  if (change == ItemPositionChange && scene()) {
    // Could add snapping or constraint logic here
  }
  return QGraphicsObject::itemChange(change, value);
}

namespace {
// The rendered pixmap carries the screen's device pixel ratio; the item's
// geometry must be in logical (device-independent) units or the diagram is
// laid out twice its drawn size on HiDPI displays.
QRectF logicalRectFor(const QPixmap &pixmap) {
  const qreal dpr =
      pixmap.devicePixelRatio() > 0.0 ? pixmap.devicePixelRatio() : 1.0;
  return QRectF(0, 0, pixmap.width() / dpr, pixmap.height() / dpr);
}
} // namespace

void MermaidTextItem::renderContent() {
  if (mermaidCode_.isEmpty()) {
#ifdef HAVE_QT_WEBENGINE
    // Ignore the completion of a render requested for the old code.
    pendingRenderId_ = 0;
#endif
    renderedContent_ = QPixmap();
    contentRect_ = QRectF(0, 0, MIN_WIDTH, MIN_HEIGHT);
    update();
    return;
  }

#ifdef HAVE_QT_WEBENGINE
  // Connect to the renderer if not already connected
  if (!mermaidConnected_) {
    connect(&MermaidRenderer::instance(), &MermaidRenderer::renderComplete,
            this, &MermaidTextItem::onMermaidRenderComplete);
    mermaidConnected_ = true;
  }

  // Generate unique request ID using static counter for thread safety
  static std::atomic<quintptr> requestCounter{0};
  pendingRenderId_ = ++requestCounter;

  // Request async rendering
  MermaidRenderer::instance().render(mermaidCode_, theme_, pendingRenderId_);
#else
  // No WebEngine - use placeholder
  renderedContent_ = createPlaceholder();
  prepareGeometryChange();
  contentRect_ = logicalRectFor(renderedContent_);
  update();
#endif
}

#ifdef HAVE_QT_WEBENGINE
void MermaidTextItem::onMermaidRenderComplete(quintptr requestId,
                                              const QPixmap &pixmap,
                                              bool success) {
  if (requestId != pendingRenderId_) {
    return; // Not our request
  }

  prepareGeometryChange();

  if (success && !pixmap.isNull()) {
    renderedContent_ = pixmap;
    contentRect_ = logicalRectFor(renderedContent_);
  } else {
    // Render failed - use placeholder
    renderedContent_ = createPlaceholder();
    contentRect_ = logicalRectFor(renderedContent_);
  }

  update();
}
#endif

QPixmap MermaidTextItem::createPlaceholder() const {
  int width = qMax(MIN_WIDTH, 300);
  int height = qMax(MIN_HEIGHT, 150);

  // Render at the screen's device pixel ratio so the placeholder text stays
  // crisp on HiDPI displays (logicalRectFor() converts the size back).
  const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
  QPixmap pixmap(qRound(width * dpr), qRound(height * dpr));
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(QColor(255, 250, 240));

  QPainter painter(&pixmap);
  painter.setPen(QPen(Qt::gray, 1, Qt::DashLine));
  painter.drawRect(0, 0, width - 1, height - 1);

  painter.setPen(Qt::darkGray);
  QFont font("Monospace", 9);
  painter.setFont(font);

  // Show truncated code
  QString displayText = mermaidCode_;
  if (displayText.length() > 100) {
    displayText = displayText.left(100) + "...";
  }

  painter.drawText(
      QRect(PADDING, PADDING, width - 2 * PADDING, height - 2 * PADDING),
      Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
      "Mermaid Diagram:\n" + displayText);

  return pixmap;
}
