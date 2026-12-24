/**
 * @file latex_text_item.cpp
 * @brief Implementation of LaTeX-enabled text graphics item with inline
 * editing.
 */
#include "latex_text_item.h"
#include "../core/scene_utils.h"
#include "latex_source.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPaintEngine>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QStyleOptionGraphicsItem>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextOption>
#include <cmath>

#ifdef HAVE_QT_WEBENGINE
#include "../core/katex_renderer.h"
#endif

#include <atomic>

namespace {
std::atomic<quintptr> s_nextRenderId{0};
} // namespace

// Unicode math symbols for LaTeX rendering
namespace LatexSymbols {
// Greek letters (lowercase and uppercase)
const QMap<QString, QString> greekLetters = {
    {"alpha", "α"},   {"beta", "β"},       {"gamma", "γ"},    {"delta", "δ"},
    {"epsilon", "ε"}, {"varepsilon", "ɛ"}, {"zeta", "ζ"},     {"eta", "η"},
    {"theta", "θ"},   {"vartheta", "ϑ"},   {"iota", "ι"},     {"kappa", "κ"},
    {"lambda", "λ"},  {"mu", "μ"},         {"nu", "ν"},       {"xi", "ξ"},
    {"omicron", "ο"}, {"pi", "π"},         {"varpi", "ϖ"},    {"rho", "ρ"},
    {"varrho", "ϱ"},  {"sigma", "σ"},      {"varsigma", "ς"}, {"tau", "τ"},
    {"upsilon", "υ"}, {"phi", "φ"},        {"varphi", "ϕ"},   {"chi", "χ"},
    {"psi", "ψ"},     {"omega", "ω"},      {"Alpha", "Α"},    {"Beta", "Β"},
    {"Gamma", "Γ"},   {"Delta", "Δ"},      {"Epsilon", "Ε"},  {"Zeta", "Ζ"},
    {"Eta", "Η"},     {"Theta", "Θ"},      {"Iota", "Ι"},     {"Kappa", "Κ"},
    {"Lambda", "Λ"},  {"Mu", "Μ"},         {"Nu", "Ν"},       {"Xi", "Ξ"},
    {"Omicron", "Ο"}, {"Pi", "Π"},         {"Rho", "Ρ"},      {"Sigma", "Σ"},
    {"Tau", "Τ"},     {"Upsilon", "Υ"},    {"Phi", "Φ"},      {"Chi", "Χ"},
    {"Psi", "Ψ"},     {"Omega", "Ω"}};

// Math operators and symbols (extended)
const QMap<QString, QString> mathSymbols = {
    // Basic operators
    {"cdot", "·"},
    {"times", "×"},
    {"div", "÷"},
    {"pm", "±"},
    {"mp", "∓"},
    {"ast", "∗"},
    {"star", "⋆"},
    {"circ", "∘"},
    {"bullet", "•"},
    {"oplus", "⊕"},
    {"ominus", "⊖"},
    {"otimes", "⊗"},
    {"oslash", "⊘"},
    {"odot", "⊙"},
    // Relations
    {"leq", "≤"},
    {"le", "≤"},
    {"geq", "≥"},
    {"ge", "≥"},
    {"neq", "≠"},
    {"ne", "≠"},
    {"approx", "≈"},
    {"equiv", "≡"},
    {"sim", "∼"},
    {"simeq", "≃"},
    {"cong", "≅"},
    {"propto", "∝"},
    {"ll", "≪"},
    {"gg", "≫"},
    {"prec", "≺"},
    {"succ", "≻"},
    {"preceq", "⪯"},
    {"succeq", "⪰"},
    {"perp", "⊥"},
    {"parallel", "∥"},
    {"asymp", "≍"},
    {"doteq", "≐"},
    {"models", "⊨"},
    {"vdash", "⊢"},
    {"dashv", "⊣"},
    // Set theory
    {"in", "∈"},
    {"notin", "∉"},
    {"ni", "∋"},
    {"subset", "⊂"},
    {"supset", "⊃"},
    {"subseteq", "⊆"},
    {"supseteq", "⊇"},
    {"nsubseteq", "⊈"},
    {"nsupseteq", "⊉"},
    {"cup", "∪"},
    {"cap", "∩"},
    {"setminus", "∖"},
    {"emptyset", "∅"},
    {"varnothing", "∅"},
    // Logic
    {"forall", "∀"},
    {"exists", "∃"},
    {"nexists", "∄"},
    {"land", "∧"},
    {"lor", "∨"},
    {"lnot", "¬"},
    {"neg", "¬"},
    {"therefore", "∴"},
    {"because", "∵"},
    {"implies", "⟹"},
    {"iff", "⟺"},
    {"top", "⊤"},
    {"bot", "⊥"},
    // Arrows
    {"rightarrow", "→"},
    {"to", "→"},
    {"leftarrow", "←"},
    {"gets", "←"},
    {"leftrightarrow", "↔"},
    {"Rightarrow", "⇒"},
    {"Leftarrow", "⇐"},
    {"Leftrightarrow", "⇔"},
    {"longrightarrow", "⟶"},
    {"longleftarrow", "⟵"},
    {"Longrightarrow", "⟹"},
    {"Longleftarrow", "⟸"},
    {"mapsto", "↦"},
    {"longmapsto", "⟼"},
    {"uparrow", "↑"},
    {"downarrow", "↓"},
    {"updownarrow", "↕"},
    {"Uparrow", "⇑"},
    {"Downarrow", "⇓"},
    {"Updownarrow", "⇕"},
    {"nearrow", "↗"},
    {"searrow", "↘"},
    {"nwarrow", "↖"},
    {"swarrow", "↙"},
    {"hookrightarrow", "↪"},
    {"hookleftarrow", "↩"},
    // Calculus and analysis
    {"infty", "∞"},
    {"partial", "∂"},
    {"nabla", "∇"},
    {"sum", "∑"},
    {"prod", "∏"},
    {"coprod", "∐"},
    {"int", "∫"},
    {"iint", "∬"},
    {"iiint", "∭"},
    {"oint", "∮"},
    {"oiint", "∯"},
    {"sqrt", "√"},
    {"cbrt", "∛"},
    {"fourthroot", "∜"},
    {"lim", "lim"},
    {"limsup", "lim sup"},
    {"liminf", "lim inf"},
    {"max", "max"},
    {"min", "min"},
    {"sup", "sup"},
    {"inf", "inf"},
    {"arg", "arg"},
    {"det", "det"},
    {"dim", "dim"},
    {"ker", "ker"},
    {"hom", "hom"},
    {"deg", "deg"},
    {"exp", "exp"},
    {"log", "log"},
    {"ln", "ln"},
    {"lg", "lg"},
    {"sin", "sin"},
    {"cos", "cos"},
    {"tan", "tan"},
    {"cot", "cot"},
    {"sec", "sec"},
    {"csc", "csc"},
    {"arcsin", "arcsin"},
    {"arccos", "arccos"},
    {"arctan", "arctan"},
    {"sinh", "sinh"},
    {"cosh", "cosh"},
    {"tanh", "tanh"},
    {"coth", "coth"},
    // Geometry
    {"angle", "∠"},
    {"measuredangle", "∡"},
    {"sphericalangle", "∢"},
    {"triangle", "△"},
    {"square", "□"},
    {"diamond", "◇"},
    {"degree", "°"},
    {"perp", "⊥"},
    {"parallel", "∥"},
    // Miscellaneous
    {"ldots", "…"},
    {"cdots", "⋯"},
    {"vdots", "⋮"},
    {"ddots", "⋱"},
    {"prime", "′"},
    {"dprime", "″"},
    {"hbar", "ℏ"},
    {"ell", "ℓ"},
    {"wp", "℘"},
    {"Re", "ℜ"},
    {"Im", "ℑ"},
    {"aleph", "ℵ"},
    {"beth", "ℶ"},
    {"gimel", "ℷ"},
    {"daleth", "ℸ"},
    {"complement", "∁"},
    {"backslash", "\\"},
    {"surd", "√"},
    {"dagger", "†"},
    {"ddagger", "‡"},
    {"S", "§"},
    {"P", "¶"},
    {"copyright", "©"},
    {"registered", "®"},
    {"trademark", "™"},
    {"pounds", "£"},
    {"euro", "€"},
    {"yen", "¥"},
    {"cent", "¢"},
    // Brackets and delimiters
    {"langle", "⟨"},
    {"rangle", "⟩"},
    {"lfloor", "⌊"},
    {"rfloor", "⌋"},
    {"lceil", "⌈"},
    {"rceil", "⌉"},
    {"lbrace", "{"},
    {"rbrace", "}"},
    {"lbrack", "["},
    {"rbrack", "]"},
    {"vert", "|"},
    {"Vert", "‖"},
    // Delimiter sizing commands (stripped - Unicode can't auto-size)
    {"left", ""},
    {"right", ""},
    {"middle", ""},
    {"big", ""},
    {"Big", ""},
    {"bigg", ""},
    {"Bigg", ""},
    {"bigl", ""},
    {"bigr", ""},
    {"Bigl", ""},
    {"Bigr", ""},
    // Special characters
    {"quad", "  "},
    {"qquad", "    "},
    {"enspace", " "},
    {"thinspace", " "},
    {"negthickspace", ""},
    {"negthinspace", ""},
    {"colon", ":"},
    {"dots", "…"},
    // Text formatting
    {"textbf", ""},
    {"textit", ""},
    {"textrm", ""},
    {"mathrm", ""},
    {"mathbf", ""},
    {"mathit", ""},
    {"mathcal", ""},
    {"mathbb", ""},
    {"mathfrak", ""}};

// Superscript characters (extended)
const QMap<QChar, QString> superscripts = {
    {'0', "⁰"}, {'1', "¹"}, {'2', "²"}, {'3', "³"}, {'4', "⁴"}, {'5', "⁵"},
    {'6', "⁶"}, {'7', "⁷"}, {'8', "⁸"}, {'9', "⁹"}, {'+', "⁺"}, {'-', "⁻"},
    {'=', "⁼"}, {'(', "⁽"}, {')', "⁾"}, {'a', "ᵃ"}, {'b', "ᵇ"}, {'c', "ᶜ"},
    {'d', "ᵈ"}, {'e', "ᵉ"}, {'f', "ᶠ"}, {'g', "ᵍ"}, {'h', "ʰ"}, {'i', "ⁱ"},
    {'j', "ʲ"}, {'k', "ᵏ"}, {'l', "ˡ"}, {'m', "ᵐ"}, {'n', "ⁿ"}, {'o', "ᵒ"},
    {'p', "ᵖ"}, {'r', "ʳ"}, {'s', "ˢ"}, {'t', "ᵗ"}, {'u', "ᵘ"}, {'v', "ᵛ"},
    {'w', "ʷ"}, {'x', "ˣ"}, {'y', "ʸ"}, {'z', "ᶻ"}};

// Subscript characters (extended)
const QMap<QChar, QString> subscripts = {
    {'0', "₀"}, {'1', "₁"}, {'2', "₂"}, {'3', "₃"}, {'4', "₄"}, {'5', "₅"},
    {'6', "₆"}, {'7', "₇"}, {'8', "₈"}, {'9', "₉"}, {'+', "₊"}, {'-', "₋"},
    {'=', "₌"}, {'(', "₍"}, {')', "₎"}, {'a', "ₐ"}, {'e', "ₑ"}, {'h', "ₕ"},
    {'i', "ᵢ"}, {'j', "ⱼ"}, {'k', "ₖ"}, {'l', "ₗ"}, {'m', "ₘ"}, {'n', "ₙ"},
    {'o', "ₒ"}, {'p', "ₚ"}, {'r', "ᵣ"}, {'s', "ₛ"}, {'t', "ₜ"}, {'u', "ᵤ"},
    {'v', "ᵥ"}, {'x', "ₓ"}};

// Blackboard bold (double-struck) letters for \mathbb
const QMap<QChar, QString> mathbb = {
    {'A', "𝔸"}, {'B', "𝔹"}, {'C', "ℂ"}, {'D', "𝔻"}, {'E', "𝔼"}, {'F', "𝔽"},
    {'G', "𝔾"}, {'H', "ℍ"}, {'I', "𝕀"}, {'J', "𝕁"}, {'K', "𝕂"}, {'L', "𝕃"},
    {'M', "𝕄"}, {'N', "ℕ"}, {'O', "𝕆"}, {'P', "ℙ"}, {'Q', "ℚ"}, {'R', "ℝ"},
    {'S', "𝕊"}, {'T', "𝕋"}, {'U', "𝕌"}, {'V', "𝕍"}, {'W', "𝕎"}, {'X', "𝕏"},
    {'Y', "𝕐"}, {'Z', "ℤ"}, {'1', "𝟙"}};

// Calligraphic letters for \mathcal
const QMap<QChar, QString> mathcal = {
    {'A', "𝒜"}, {'B', "ℬ"}, {'C', "𝒞"}, {'D', "𝒟"}, {'E', "ℰ"}, {'F', "ℱ"},
    {'G', "𝒢"}, {'H', "ℋ"}, {'I', "ℐ"}, {'J', "𝒥"}, {'K', "𝒦"}, {'L', "ℒ"},
    {'M', "ℳ"}, {'N', "𝒩"}, {'O', "𝒪"}, {'P', "𝒫"}, {'Q', "𝒬"}, {'R', "ℛ"},
    {'S', "𝒮"}, {'T', "𝒯"}, {'U', "𝒰"}, {'V', "𝒱"}, {'W', "𝒲"}, {'X', "𝒳"},
    {'Y', "𝒴"}, {'Z', "𝒵"}};

// Fraktur letters for \mathfrak
const QMap<QChar, QString> mathfrak = {
    {'A', "𝔄"}, {'B', "𝔅"}, {'C', "ℭ"}, {'D', "𝔇"}, {'E', "𝔈"}, {'F', "𝔉"},
    {'G', "𝔊"}, {'H', "ℌ"}, {'I', "ℑ"}, {'J', "𝔍"}, {'K', "𝔎"}, {'L', "𝔏"},
    {'M', "𝔐"}, {'N', "𝔑"}, {'O', "𝔒"}, {'P', "𝔓"}, {'Q', "𝔔"}, {'R', "ℜ"},
    {'S', "𝔖"}, {'T', "𝔗"}, {'U', "𝔘"}, {'V', "𝔙"}, {'W', "𝔚"}, {'X', "𝔛"},
    {'Y', "𝔜"}, {'Z', "ℨ"}};

// Mathematical italic letters for variable styling
const QMap<QChar, QString> mathItalic = {
    {'A', "𝐴"}, {'B', "𝐵"}, {'C', "𝐶"}, {'D', "𝐷"}, {'E', "𝐸"}, {'F', "𝐹"},
    {'G', "𝐺"}, {'H', "𝐻"}, {'I', "𝐼"}, {'J', "𝐽"}, {'K', "𝐾"}, {'L', "𝐿"},
    {'M', "𝑀"}, {'N', "𝑁"}, {'O', "𝑂"}, {'P', "𝑃"}, {'Q', "𝑄"}, {'R', "𝑅"},
    {'S', "𝑆"}, {'T', "𝑇"}, {'U', "𝑈"}, {'V', "𝑉"}, {'W', "𝑊"}, {'X', "𝑋"},
    {'Y', "𝑌"}, {'Z', "𝑍"}, {'a', "𝑎"}, {'b', "𝑏"}, {'c', "𝑐"}, {'d', "𝑑"},
    {'e', "𝑒"}, {'f', "𝑓"}, {'g', "𝑔"}, {'h', "ℎ"}, {'i', "𝑖"}, {'j', "𝑗"},
    {'k', "𝑘"}, {'l', "𝑙"}, {'m', "𝑚"}, {'n', "𝑛"}, {'o', "𝑜"}, {'p', "𝑝"},
    {'q', "𝑞"}, {'r', "𝑟"}, {'s', "𝑠"}, {'t', "𝑡"}, {'u', "𝑢"}, {'v', "𝑣"},
    {'w', "𝑤"}, {'x', "𝑥"}, {'y', "𝑦"}, {'z', "𝑧"}};
} // namespace LatexSymbols

// Convert plain text to HTML while preserving user-authored line breaks.
static QString plainTextToHtmlPreservingNewlines(QString text) {
  text.replace("\r\n", "\n");
  text.replace('\r', '\n');

  QString html = text.toHtmlEscaped();
  html.replace('\n', "<br/>");
  // Preserve tab characters as four non-breaking spaces
  html.replace('\t', "&nbsp;&nbsp;&nbsp;&nbsp;");
  // Preserve runs of multiple spaces: replace each pair of consecutive spaces
  // with a space followed by a non-breaking space so the browser/QTextDocument
  // does not collapse them.
  QString prev;
  do {
    prev = html;
    html.replace("  ", " &nbsp;");
  } while (html != prev);
  return html;
}

// LatexTextEdit implementation
// (Qt style sheets have no box-shadow / line-height; they only warned.)
LatexTextEdit::LatexTextEdit(QWidget *parent) : QTextEdit(parent) {
  setFrameStyle(QFrame::NoFrame);
  // No wrapping: the item renders lines as typed, so the editor must too. It
  // grows with the text (LatexTextItem::resizeEditor) instead of scrolling.
  setLineWrapMode(QTextEdit::NoWrap);
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setStyleSheet("QTextEdit {"
                "  background-color: #1a1a24;"
                "  color: #e0e6f4;"
                "  border: 1px solid #4a5568;"
                "  border-radius: 6px;"
                "  padding: 4px 6px;"
                "  selection-background-color: #3d4f6f;"
                "  selection-color: #ffffff;"
                "}"
                "QTextEdit:focus {"
                "  border: 1px solid #6b8cce;"
                "  background-color: #1e1e2e;"
                "}");
  setPlaceholderText(tr("Text, or $x^2$ for math\n"
                        "Ctrl+Enter: done    Esc: cancel"));
}

// The editor must show the item's own font so text does not change on commit.
// The application style sheet sets a font family on every widget, which beats
// setFont(), so the family has to be repeated in this widget's own sheet.
void LatexTextEdit::setItemFont(const QFont &font) {
  if (baseStyleSheet_.isEmpty())
    baseStyleSheet_ = styleSheet();
  QString family = font.family();
  family.remove(QLatin1Char('"'));
  setStyleSheet(
      baseStyleSheet_ +
      QStringLiteral("QTextEdit { font-family: \"%1\"; }").arg(family));
  setFont(font);
}
void LatexTextEdit::focusOutEvent(QFocusEvent *event) {
  QTextEdit::focusOutEvent(event);
  // Only moving on to something else finishes editing. Popups, the menu bar,
  // dialogs and switching to another application (say, to copy a formula)
  // leave the editor open.
  if (event->reason() == Qt::PopupFocusReason ||
      event->reason() == Qt::MenuBarFocusReason ||
      event->reason() == Qt::ActiveWindowFocusReason ||
      event->reason() == Qt::OtherFocusReason) {
    return;
  }
  emit editingFinished();
}

void LatexTextEdit::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    emit editingCancelled();
    return;
  }
  // Ctrl+Enter finishes editing (plain Enter starts a new line)
  if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
      (event->modifiers() & Qt::ControlModifier)) {
    emit editingFinished();
    return;
  }
  QTextEdit::keyPressEvent(event);
}

// Math-friendly font selection helper with optimized font stack
static QFont selectMathFont(int pointSize) {
  // Priority list of math-friendly fonts with excellent Unicode coverage
  // These fonts are known for high-quality mathematical symbol rendering
  static const QStringList mathFonts = {
      "STIX Two Math",     // Modern STIX font - excellent math support
      "STIX Two Text",     // STIX for text with math
      "STIXGeneral",       // Classic STIX
      "Cambria Math",      // Microsoft's math font
      "Latin Modern Math", // LaTeX default font
      "Asana Math",        // High-quality open-source math font
      "XITS Math",         // Extended STIX
      "DejaVu Serif",      // Good Unicode coverage
      "FreeSerif",         // GNU FreeFont with math symbols
      "Liberation Serif",  // Free serif font
      "Noto Serif",        // Google's universal font
      "Times New Roman",   // Classic fallback
      "serif"              // System serif fallback
  };

  QFontDatabase fontDb;
  for (const QString &fontName : mathFonts) {
    if (fontDb.hasFamily(fontName)) {
      QFont font(fontName, pointSize);
      font.setStyleHint(QFont::Serif, QFont::PreferAntialias);
      font.setHintingPreference(QFont::PreferFullHinting);
      return font;
    }
  }
  // Ultimate fallback with proper styling
  QFont fallback("serif", pointSize);
  fallback.setStyleHint(QFont::Serif, QFont::PreferAntialias);
  return fallback;
}

// LatexTextItem implementation
LatexTextItem::LatexTextItem(QGraphicsItem *parent)
    : QGraphicsObject(parent), textColor_(Qt::white), font_(selectMathFont(14)),
      isEditing_(false), proxyWidget_(nullptr), textEdit_(nullptr)
#ifdef HAVE_QT_WEBENGINE
      ,
      pendingRenderId_(0), katexConnected_(false)
#endif
{
  setFlags(ItemIsSelectable | ItemIsMovable | ItemIsFocusable |
           ItemSendsGeometryChanges);
  setAcceptHoverEvents(true);

  // Initialize with empty content rectangle
  contentRect_ = QRectF(0, 0, MIN_WIDTH, MIN_HEIGHT);
}

LatexTextItem::~LatexTextItem() {
  // The proxyWidget_ is a child of this item, so it will be automatically
  // deleted
  proxyWidget_ = nullptr;
  textEdit_ = nullptr;
#ifdef HAVE_QT_WEBENGINE
  KatexRenderer::instance().cancel(pendingRenderId_);
#endif
}

QRectF LatexTextItem::boundingRect() const {
  if (isEditing_ && textEdit_) {
    // The editor sits at (3, 5); keep the same margin around it.
    return QRectF(0, 0, textEdit_->width() + 6, textEdit_->height() + 10);
  }
  return contentRect_.adjusted(-PADDING, -PADDING, PADDING, PADDING);
}

void LatexTextItem::paint(QPainter *painter,
                          const QStyleOptionGraphicsItem *option,
                          QWidget * /*widget*/) {
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setRenderHint(QPainter::TextAntialiasing, true);
  painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

  if (isEditing_) {
    // Draw a subtle background when editing with soft shadow effect
    QRectF bgRect = boundingRect();
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(30, 30, 35, 220));
    painter->drawRoundedRect(bgRect, 6, 6);
    return;
  }

  painter->save();
  unmirror(*painter, mirrorOf(*painter), visibleCentre());

  // Vector targets (SVG / PDF export, printing) get real text for plain
  // text, so it stays selectable and sharp; only LaTeX math is an image.
  const QPaintEngine *engine = painter->paintEngine();
  const bool vectorTarget = engine && (engine->type() == QPaintEngine::SVG ||
                                       engine->type() == QPaintEngine::Pdf ||
                                       engine->type() == QPaintEngine::Picture);
  if (fallbackDoc_) {
    // Drawn as text, so it stays sharp at any zoom and in PDF/SVG.
    painter->save();
    painter->translate(PADDING, PADDING);
    if (vectorTarget && documentHasMath_) {
      // Exports embed math as an image (and say so); draw it oversized.
      constexpr qreal kScale = 4.0;
      QPixmap image((contentRect_.size() * kScale).toSize());
      image.setDevicePixelRatio(kScale);
      image.fill(Qt::transparent);
      QPainter imagePainter(&image);
      imagePainter.setRenderHint(QPainter::Antialiasing, true);
      imagePainter.setRenderHint(QPainter::TextAntialiasing, true);
      drawDocument(&imagePainter);
      imagePainter.end();
      painter->drawPixmap(contentRect_, image, QRectF(image.rect()));
    } else {
      drawDocument(painter);
    }
    painter->restore();
  } else if (!renderedContent_.isNull()) {
    // Drawn into contentRect_, which is scaled ahead of a pending re-render
    // (e.g. while resizing) so the old image tracks the new size meanwhile.
    // KaTeX renders opaque colours, so apply the text opacity here.
    painter->save();
    painter->setOpacity(painter->opacity() * textColor_.alphaF());
    painter->drawPixmap(contentRect_.translated(PADDING, PADDING),
                        renderedContent_, QRectF(renderedContent_.rect()));
    painter->restore();
  } else if (!text_.isEmpty()) {
    // Fallback: draw plain text if rendering failed
    painter->setFont(font_);
    painter->setPen(textColor_);
    painter->drawText(contentRect_, Qt::AlignLeft | Qt::AlignVCenter, text_);
  }

  painter->restore();

  // Draw selection highlight with refined styling
  const bool selected = option && (option->state & QStyle::State_Selected);
  if (selected) {
    // Main selection border
    painter->setPen(QPen(QColor(0, 122, 204, 200), 1.5, Qt::SolidLine));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(boundingRect().adjusted(1, 1, -1, -1), 4, 4);

    // Corner handles for resize hint
    qreal handleSize = 4;
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(0, 122, 204));
    QRectF br = boundingRect();
    painter->drawEllipse(QPointF(br.left(), br.top()), handleSize / 2,
                         handleSize / 2);
    painter->drawEllipse(QPointF(br.right(), br.top()), handleSize / 2,
                         handleSize / 2);
    painter->drawEllipse(QPointF(br.left(), br.bottom()), handleSize / 2,
                         handleSize / 2);
    painter->drawEllipse(QPointF(br.right(), br.bottom()), handleSize / 2,
                         handleSize / 2);
  }
}

void LatexTextItem::setText(const QString &text) {
  if (text_ == text) {
    return;
  }

  // contentRect_ can change during renderContent(), notify scene first.
  prepareGeometryChange();
  text_ = text;
  renderContent();
  update();
  emit textChanged();
}

QList<QRectF> LatexTextItem::lineRects() const {
  QList<QRectF> rects;
  if (fallbackDoc_) {
    const QPointF inset = QPointF(PADDING, PADDING) +
                          (documentHasMath_ ? QPointF(3, 3) : QPointF());
    const QAbstractTextDocumentLayout *layout = fallbackDoc_->documentLayout();
    for (QTextBlock block = fallbackDoc_->begin(); block.isValid();
         block = block.next()) {
      const QPointF corner = layout->blockBoundingRect(block).topLeft();
      for (int i = 0; i < block.layout()->lineCount(); ++i) {
        const QRectF line = block.layout()->lineAt(i).naturalTextRect();
        if (line.width() > 0)
          rects.append(line.translated(corner + inset));
      }
    }
  }
  if (rects.isEmpty())
    rects.append(visibleRect());
  return rects;
}

void LatexTextItem::setWrapWidth(qreal width) {
  width = qMax<qreal>(0, width);
  if (qFuzzyCompare(wrapWidth_ + 1, width + 1))
    return;
  prepareGeometryChange();
  wrapWidth_ = width;
  renderContent();
  update();
}

void LatexTextItem::setTextColor(const QColor &color) {
  prepareGeometryChange();
  textColor_ = color;
  renderContent();
  update();
}

void LatexTextItem::setFont(const QFont &font) {
  if (font_ == font) {
    return;
  }

  // Font changes can alter boundingRect via renderContent().
  prepareGeometryChange();
  font_ = font;
  if (textEdit_) {
    textEdit_->setItemFont(font_);
    if (isEditing_)
      resizeEditor();
  }
  renderContent();
  // Applied now against the (possibly scaled preview) layout; a pending KaTeX
  // render keeps the anchor and re-applies it to the exact final size.
#ifdef HAVE_QT_WEBENGINE
  applyPendingAnchor(/*consume=*/!pendingRenderId_);
#else
  applyPendingAnchor();
#endif
  update();
}

void LatexTextItem::startEditing() {
  if (isEditing_)
    return;

  prepareGeometryChange();
  isEditing_ = true;

  // Create the text edit widget if it doesn't exist
  if (!proxyWidget_) {
    textEdit_ = new LatexTextEdit();
    textEdit_->setItemFont(font_);
    connect(textEdit_, &LatexTextEdit::editingFinished, this,
            &LatexTextItem::onEditingFinished);
    connect(textEdit_, &LatexTextEdit::editingCancelled, this,
            &LatexTextItem::onEditingCancelled);

    proxyWidget_ = new QGraphicsProxyWidget(this);
    proxyWidget_->setWidget(textEdit_);
    connect(textEdit_, &QTextEdit::textChanged, this,
            &LatexTextItem::resizeEditor);
  }

  // Set the current text
  textEdit_->setPlainText(text_);

  resizeEditor();

  // Put the editor's text where the rendered text is, so nothing jumps:
  // border + padding + document margin inside the editor, against the item's
  // padding + document margin.
  proxyWidget_->setPos(PADDING + 4 - 11, PADDING + 4 - 9);
  proxyWidget_->setEnabled(true);
  proxyWidget_->show();

  // Set focus after a short delay to ensure widget is ready
  // Use QPointer to safely handle case where this object is destroyed
  QPointer<LatexTextEdit> safeTextEdit = textEdit_;
  QMetaObject::invokeMethod(
      textEdit_,
      [safeTextEdit]() {
        if (safeTextEdit) {
          safeTextEdit->setFocus();
          safeTextEdit->moveCursor(QTextCursor::End);
        }
      },
      Qt::QueuedConnection);

  update();
}

void LatexTextItem::resizeEditor() {
  if (!textEdit_ || !proxyWidget_)
    return;
  const QFontMetrics fm(textEdit_->font());
  int placeholderWidth = 0;
  const QStringList hint = textEdit_->placeholderText().split(u'\n');
  for (const QString &line : hint)
    placeholderWidth = qMax(placeholderWidth, fm.horizontalAdvance(line));

  // Chrome: 1px border, 6/4px padding, 4px document margin, room for cursor.
  const QTextDocument *doc = textEdit_->document();
  const int textWidth = static_cast<int>(std::ceil(doc->idealWidth()));
  const int textHeight = static_cast<int>(std::ceil(doc->size().height()));
  const QSize size(
      qMax(textWidth, placeholderWidth + 8) + 26,
      qMax(textHeight, static_cast<int>(hint.size()) * fm.lineSpacing() + 8) +
          12);
  if (size == textEdit_->size() && proxyWidget_->size().toSize() == size)
    return;
  prepareGeometryChange();
  textEdit_->setFixedSize(size);
  // The proxy keeps the minimum size it read when the editor was embedded,
  // which left a dead strip under a small editor.
  proxyWidget_->setMinimumSize(size);
  proxyWidget_->setMaximumSize(size);
  proxyWidget_->resize(size);
  textEdit_->ensureCursorVisible();
}

bool LatexTextItem::hasLatex() const {
  return text_.contains(LatexSource::mathPattern());
}

void LatexTextItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    startEditing();
    event->accept();
  } else {
    QGraphicsObject::mouseDoubleClickEvent(event);
  }
}

QVariant LatexTextItem::itemChange(GraphicsItemChange change,
                                   const QVariant &value) {
  // Resizing goes through setFont() (handles, canvas), so a transform is left
  // alone: rewriting it here reset the font to 14pt and discarded rotations,
  // perspective and any transform loaded from a project.
  return QGraphicsObject::itemChange(change, value);
}

void LatexTextItem::closeEditor() {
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

void LatexTextItem::onEditingFinished() { finishEditing(); }

void LatexTextItem::onEditingCancelled() {
  // Esc on a brand-new item that already has typed text keeps the text:
  // "reverting" a new item deletes it, silently throwing the typing away.
  // (Re-editing existing text still reverts to what it was.)
  if (text_.isEmpty() && textEdit_ &&
      !textEdit_->toPlainText().trimmed().isEmpty()) {
    finishEditing();
    return;
  }
  // Revert to previous text and stop editing
  prepareGeometryChange();
  isEditing_ = false;
  closeEditor();
  update();
  // Owners clean up items whose edit was aborted before any content was
  // committed (prevents invisible empty items from lingering in the scene).
  emit editingCancelled();
}

#ifdef HAVE_QT_WEBENGINE
void LatexTextItem::onKatexRenderComplete(quintptr requestId,
                                          const QPixmap &pixmap, bool success) {
  // Check if this is our request
  if (requestId != pendingRenderId_) {
    return;
  }

  pendingRenderId_ = 0;

  if (success && !pixmap.isNull()) {
    prepareGeometryChange();
    fallbackDoc_.reset();
    renderedContent_ = pixmap;
    renderedPointSize_ = pendingPointSize_;
    contentRect_ = QRectF(0, 0, pixmap.width() / pixmap.devicePixelRatio(),
                          pixmap.height() / pixmap.devicePixelRatio());
    update();
  } else {
    // Fallback to Unicode rendering on failure
    prepareGeometryChange();
    layoutDocument();
    update();
  }
  applyPendingAnchor();
}
#endif

void LatexTextItem::keepAnchorOnNextLayout(const QPointF &fraction,
                                           const QPointF &scenePoint) {
  hasPendingAnchor_ = true;
  anchorFraction_ = fraction;
  anchorScenePoint_ = scenePoint;
}

void LatexTextItem::applyPendingAnchor(bool consume) {
  if (!hasPendingAnchor_)
    return;
  if (consume)
    hasPendingAnchor_ = false;
  const QRectF br = boundingRect();
  const QPointF local(br.left() + br.width() * anchorFraction_.x(),
                      br.top() + br.height() * anchorFraction_.y());
  setPos(pos() + (anchorScenePoint_ - mapToScene(local)));
}

void LatexTextItem::finishEditing() {
  if (!isEditing_)
    return;

  prepareGeometryChange();
  isEditing_ = false;

  // Get the text from the editor
  const QString previous = text_;
  if (textEdit_) {
    text_ = textEdit_->toPlainText();
  }

  closeEditor();
  renderContent();
  update();

  // Looking at a label without changing it must not mark the drawing dirty.
  const bool changed = text_ != previous;
  QPointer<LatexTextItem> self(this);
  emit editingFinished();
  if (self && changed)
    emit textChanged();
}

void LatexTextItem::renderContent() {
#ifdef HAVE_QT_WEBENGINE
  // Any render still in flight is superseded by this one; a synchronous
  // result below (cache hit, fallback, empty text) must not be overwritten
  // later by that older, differently sized image. If it is still queued,
  // drop it so rapid changes (resize drags) don't pile up stale renders.
  KatexRenderer::instance().cancel(pendingRenderId_);
  pendingRenderId_ = 0;
#endif
  if (text_.isEmpty()) {
    renderedContent_ = QPixmap();
    fallbackDoc_.reset();
    contentRect_ = QRectF(0, 0, MIN_WIDTH, MIN_HEIGHT);
    return;
  }

#ifdef HAVE_QT_WEBENGINE
  // Use KaTeX for rendering if available and text contains LaTeX
  if (hasLatex()) {
    // Connect to renderer if not already connected
    if (!katexConnected_) {
      connect(&KatexRenderer::instance(), &KatexRenderer::renderComplete, this,
              &LatexTextItem::onKatexRenderComplete);
      katexConnected_ = true;
    }

    // KaTeX only renders math, so fold the plain-text runs and every $...$
    // segment into a single expression; otherwise surrounding words (and all
    // but the first formula) would silently disappear.
    const QString latex = LatexSource::composeKatexSource(text_);
    // KaTeX takes a CSS pixel size and then scales its output by 1.21em;
    // the item's font is in points (1pt = 4/3 px at 96 dpi). Convert so a
    // formula matches plain text of the same font size.
    const qreal pointSize =
        font_.pointSizeF() > 0 ? font_.pointSizeF() : font_.pointSize();
    const int katexPixelSize = qMax(1, qRound(pointSize * 4.0 / 3.0 / 1.21));
    // Check cache first
    QPixmap cached = KatexRenderer::instance().getCached(latex, textColor_,
                                                         katexPixelSize, false);
    if (!cached.isNull()) {
      fallbackDoc_.reset();
      renderedContent_ = cached;
      renderedPointSize_ = pointSize;
      contentRect_ = QRectF(
          0, 0, renderedContent_.width() / renderedContent_.devicePixelRatio(),
          renderedContent_.height() / renderedContent_.devicePixelRatio());
      return;
    }

    // Request async render (unique id; a recycled item address must never
    // match an in-flight request from a destroyed item)
    pendingRenderId_ = s_nextRenderId.fetch_add(1) + 1;
    KatexRenderer::instance().render(latex, textColor_, katexPixelSize, false,
                                     pendingRenderId_);

    pendingPointSize_ = pointSize;

    // Keep showing the previous rendering until the new one arrives
    // (collapsing to a placeholder made resizing flicker), scaled to the new
    // font size so a resize follows the mouse instantly; only a first render
    // needs the placeholder.
    if (renderedContent_.isNull() && !fallbackDoc_) {
      contentRect_ = QRectF(0, 0, MIN_WIDTH, MIN_HEIGHT);
    } else if (renderedPointSize_ > 0) {
      const qreal k = pointSize / renderedPointSize_;
      contentRect_ = QRectF(
          0, 0,
          renderedContent_.width() / renderedContent_.devicePixelRatio() * k,
          renderedContent_.height() / renderedContent_.devicePixelRatio() * k);
    }
    return;
  }
#endif

  layoutDocument();
}

void LatexTextItem::layoutDocument() {
  const QString &text = text_;
  // Parse the text and convert LaTeX expressions
  QString htmlContent;
  auto it = LatexSource::mathPattern().globalMatch(text);

  int lastEnd = 0;
  while (it.hasNext()) {
    QRegularExpressionMatch match = it.next();
    // Add plain text before the match
    if (match.capturedStart() > lastEnd) {
      QString plainPart = text.mid(lastEnd, match.capturedStart() - lastEnd);
      htmlContent += plainTextToHtmlPreservingNewlines(plainPart);
    }
    // Convert LaTeX to HTML with enhanced styling for math expressions
    QString latex =
        match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
    QString converted = latexToHtml(latex);
    // Wrap LaTeX content in styled span with letter-spacing for better visual
    // distinction
    // No colour here: it comes from the paint context, opacity included.
    htmlContent +=
        "<span style='letter-spacing: 0.5px;'>" + converted + "</span>";
    lastEnd = match.capturedEnd();
  }

  // Add remaining plain text after the last match
  if (lastEnd < text.length()) {
    htmlContent += plainTextToHtmlPreservingNewlines(text.mid(lastEnd));
  }

  // If no matches were found (no LaTeX), htmlContent will be empty, so use
  // plain text
  if (htmlContent.isEmpty()) {
    htmlContent = plainTextToHtmlPreservingNewlines(text);
  }

  documentHasMath_ = hasLatex();
  fallbackDoc_ = std::make_unique<QTextDocument>();
  QFont renderFont = font_;
  // Slightly increase font size for better readability of math symbols
  if (documentHasMath_ && renderFont.pointSizeF() > 0) {
    renderFont.setPointSizeF(renderFont.pointSizeF() + 1);
  }
  fallbackDoc_->setDefaultFont(renderFont);
  fallbackDoc_->setHtml(htmlContent);
  fallbackDoc_->setTextWidth(-1); // No word wrap
  QSizeF size = fallbackDoc_->size();
  if (wrapWidth_ > 0 && size.width() > wrapWidth_) {
    QTextOption option(Qt::AlignHCenter);
    option.setWrapMode(QTextOption::WordWrap);
    fallbackDoc_->setDefaultTextOption(option);
    fallbackDoc_->setTextWidth(wrapWidth_);
    // As narrow as the broken lines; a long word may make it wider.
    fallbackDoc_->setTextWidth(std::ceil(fallbackDoc_->idealWidth()));
    size = fallbackDoc_->size();
  }
  const int extraPadding = documentHasMath_ ? 6 : 2;
  renderedContent_ = QPixmap();
  renderedPointSize_ = 0;
  contentRect_ = QRectF(
      0, 0,
      // As wide as the writing: a short word must not claim MIN_WIDTH (that
      // is for the empty placeholder), or it cannot be centred or outlined.
      qMax(static_cast<int>(std::ceil(size.width())) + extraPadding,
           MIN_HEIGHT),
      qMax(static_cast<int>(std::ceil(size.height())) + extraPadding,
           MIN_HEIGHT));
}

void LatexTextItem::drawDocument(QPainter *painter) const {
  painter->save();
  if (documentHasMath_)
    painter->translate(3, 3); // centred in the extra padding
  QAbstractTextDocumentLayout::PaintContext context;
  context.palette.setColor(QPalette::Text, textColor_);
  fallbackDoc_->documentLayout()->draw(painter, context);
  painter->restore();
}

QString LatexTextItem::latexToHtml(const QString &latex) {
  static const LatexSource::MathSymbols symbols = {
      [](const QString &name) {
        if (LatexSymbols::greekLetters.contains(name))
          return LatexSymbols::greekLetters.value(name);
        return LatexSymbols::mathSymbols.value(name); // null if unknown
      },
      [](const QString &alphabet, QChar ch) {
        if (alphabet == QLatin1String("mathbb"))
          return LatexSymbols::mathbb.value(ch);
        if (alphabet == QLatin1String("mathcal"))
          return LatexSymbols::mathcal.value(ch);
        return LatexSymbols::mathfrak.value(ch);
      },
      [](QChar ch) { return LatexSymbols::mathItalic.value(ch, QString(ch)); }};
  return LatexSource::mathToHtml(latex, symbols);
}
