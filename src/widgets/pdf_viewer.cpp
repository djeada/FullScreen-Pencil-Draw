/**
 * @file pdf_viewer.cpp
 * @brief Implementation of PDF viewing widget with annotation support.
 */
#include "pdf_viewer.h"

#ifdef HAVE_QT_PDF

#include "../core/app_constants.h"
#include "../core/box_item.h"
#include "../core/fill_utils.h"
#include "../core/item_store.h"
#include "../tools/tool.h"
#include "../tools/tool_manager.h"
#include "item_painting.h"
#include "latex_text_item.h"
#include "mermaid_text_item.h"
#include "search_bar.h"
#include "text_on_path_item.h"
#include "transform_handle_item.h"
#include <QApplication>
#include <QBuffer>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsRectItem>
#include <QInputDialog>
#include <QLibraryInfo>
#include <QMenu>
#include <QMouseEvent>
#include <QPdfSearchModel>
#include <QPdfWriter>
#include <QPointer>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QStyleOptionGraphicsItem>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

/// Item property holding the last recorded text of a text annotation.
const char kEditText[] = "editUndoText";
/// Item data key marking ink drawn on the inverted (dark mode) page.
constexpr int kDarkInkKey = 0x444b49; // "DKI"

/// The current text of a text / diagram annotation (null for other items).
QString annotationText(QGraphicsItem *item) {
  if (auto *text = dynamic_cast<LatexTextItem *>(item))
    return text->text();
  if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item))
    return mermaid->mermaidCode();
  if (auto *onPath = dynamic_cast<TextOnPathItem *>(item))
    return onPath->text();
  return QString();
}

/// Shows the page an action belongs to before replaying it: undoing a move or
/// restyle on a hidden page otherwise looks like undo did nothing.
class PageAction : public Action {
public:
  PageAction(std::unique_ptr<Action> inner, std::function<void()> showPage,
             std::function<void()> replayed)
      : inner_(std::move(inner)), showPage_(std::move(showPage)),
        replayed_(std::move(replayed)) {}
  void undo() override {
    showPage_();
    inner_->undo();
    replayed_();
  }
  void redo() override {
    showPage_();
    inner_->redo();
    replayed_();
  }
  QString description() const override { return inner_->description(); }
  void collectReferencedItems(QVector<ItemId> &out) const override {
    inner_->collectReferencedItems(out);
  }
  std::size_t memoryCost() const override { return inner_->memoryCost(); }

private:
  std::unique_ptr<Action> inner_;
  std::function<void()> showPage_;
  std::function<void()> replayed_;
};

/// @p r, a text rectangle as QPdfSearchModel reports it, on the page as it is
/// rendered when turned by @p rotation; @p page is that page's size in points.
QRectF turnedTextRect(const QRectF &r, const QSizeF &page, int rotation) {
  const qreal w = page.width(), h = page.height();
  switch (rotation) {
  case 90:
    return QRectF(h - r.bottom(), r.x(), r.height(), r.width());
  case 180:
    return QRectF(w - r.right(), h - r.bottom(), r.width(), r.height());
  case 270:
    return QRectF(w - h + r.y(), h - r.right(), r.height(), r.width());
  default:
    return r;
  }
}

/// Draw a rendered page into an exported PDF in whichever way keeps the file
/// smaller: text and line art compress far better losslessly (and stay sharp)
/// once their smoothed edges use fewer shades, photographs as JPEG.
void drawPageImage(QPainter &painter, const QRectF &target,
                   const QImage &page) {
  const QImage flat = page.convertToFormat(QImage::Format_RGB32);
  QImage shades = flat.copy();
  int step[256];
  for (int v = 0; v < 256; ++v)
    step[v] = qMin(255, (v + 8) / 17 * 17);
  for (int y = 0; y < flat.height(); ++y) {
    const auto *in = reinterpret_cast<const QRgb *>(flat.constScanLine(y));
    auto *out = reinterpret_cast<QRgb *>(shades.scanLine(y));
    for (int x = 1; x + 1 < flat.width(); ++x) {
      // Flat areas keep their exact colour; only edges are simplified.
      if (in[x] != in[x - 1] && in[x] != in[x + 1])
        out[x] =
            qRgb(step[qRed(in[x])], step[qGreen(in[x])], step[qBlue(in[x])]);
    }
  }
  const qsizetype lossless =
      qCompress(shades.constBits(), shades.sizeInBytes(), 1).size();
  QBuffer jpeg;
  jpeg.open(QIODevice::WriteOnly);
  flat.save(&jpeg, "JPG", 94); // what the PDF writer would otherwise store
  const bool keepSharp = lossless < jpeg.size();
  painter.setRenderHint(QPainter::LosslessImageRendering, keepSharp);
  painter.drawImage(target, keepSharp ? shades : flat);
  painter.setRenderHint(QPainter::LosslessImageRendering, false);
}

/// Ink that was bright on the dark page is invisible on white paper: if
/// @p item is (almost) all near-white, paint it inverted and return true.
bool paintInvertedIfPale(QPainter *painter, QGraphicsItem *item,
                         const QTransform &pageTransform) {
  const QRectF bounds =
      item->mapRectToScene(item->boundingRect() | item->childrenBoundingRect());
  const qreal scale = 2.0; // supersample: the result is a bitmap
  const QSize size = (bounds.size() * scale).toSize();
  if (size.isEmpty() || qint64(size.width()) * size.height() > 40'000'000)
    return false;
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  {
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    p.translate(-bounds.topLeft());
    paintItemTree(&p, item, p.worldTransform(), /*paintSelection=*/false);
  }
  image = image.convertToFormat(QImage::Format_ARGB32);
  qint64 painted = 0;
  qint64 pale = 0;
  for (int y = 0; y < image.height(); ++y) {
    const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      if (qAlpha(line[x]) > 16) {
        ++painted;
        pale += qGray(line[x]) > 215;
      }
    }
  }
  if (painted == 0 || pale * 10 < painted * 9)
    return false;
  image.invertPixels(QImage::InvertRgb);
  painter->save();
  painter->setWorldTransform(pageTransform);
  painter->drawImage(bounds, image);
  painter->restore();
  return true;
}

} // namespace

/// The restylable look of one annotation (or one part of a group).
struct PdfViewer::Style {
  QPen pen;
  QBrush brush;
  QColor text; ///< valid for text annotations only
  bool highlighter = false;
  bool strokeStyleable = false; ///< can be dashed or dotted
  bool fillable = false;
  qreal corner = -1; ///< corner radius of a box; -1 for others
  bool operator==(const Style &o) const {
    return pen == o.pen && brush == o.brush && text == o.text &&
           corner == o.corner;
  }
};

struct PdfViewer::Restyle {
  struct Part {
    ItemId id;           ///< top-level annotation
    QGraphicsItem *item; ///< lives exactly as long as that annotation
    Style before, after;
  };
  QString kind;
  QList<Part> parts;
  QElapsedTimer age;
};

/// Everything resizing or rotating can change about an annotation.
struct PdfViewer::ShapeState {
  ItemId id;
  QTransform transform;
  QPointF pos;
  QVariant geometry;
  QFont font;

  static ShapeState of(const ItemId &id, QGraphicsItem *item) {
    ShapeState state{id, item->transform(), item->pos(),
                     TransformHandleItem::geometryOf(item), QFont()};
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      state.font = text->font();
    return state;
  }
  void applyTo(QGraphicsItem *item) const {
    item->setTransform(transform);
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      if (text->font() != font)
        text->setFont(font);
    item->setPos(pos);
    TransformHandleItem::setGeometry(item, geometry);
  }
  bool operator==(const ShapeState &o) const {
    return id == o.id && transform == o.transform && pos == o.pos &&
           geometry == o.geometry && font == o.font;
  }
};

/// Positions before / after a run of arrow-key nudges.
struct PdfViewer::Nudge {
  QHash<ItemId, QPair<QPointF, QPointF>> positions;
};

// --- PdfPageItem Implementation ---

PdfPageItem::PdfPageItem(QGraphicsItem *parent)
    : QGraphicsPixmapItem(parent), inverted_(false) {
  setFlag(QGraphicsItem::ItemIsSelectable, false);
  setFlag(QGraphicsItem::ItemIsMovable, false);
  setZValue(-1000); // Behind all other items
  setTransformationMode(Qt::SmoothTransformation);
}

void PdfPageItem::setPageImage(const QImage &image) {
  originalImage_ = image;
  updatePixmap();
}

void PdfPageItem::setInverted(bool inverted) {
  if (inverted_ != inverted) {
    inverted_ = inverted;
    updatePixmap();
  }
}

void PdfPageItem::updatePixmap() {
  if (originalImage_.isNull()) {
    setPixmap(QPixmap());
    return;
  }

  if (inverted_) {
    QImage inverted = originalImage_.copy();
    inverted.invertPixels(QImage::InvertRgb);
    setPixmap(QPixmap::fromImage(inverted));
  } else {
    setPixmap(QPixmap::fromImage(originalImage_));
  }
}

// --- PdfViewer Implementation ---

PdfViewer::PdfViewer(QWidget *parent)
    : QGraphicsView(parent), document_(std::make_unique<PdfDocument>()),
      overlayManager_(std::make_unique<PdfOverlayManager>()),
      pageItem_(nullptr), scene_(new QGraphicsScene(this)),
      sceneController_(nullptr), toolManager_(nullptr),
      specialTool_(SpecialTool::None), currentPage_(0), renderDpi_(DEFAULT_DPI),
      pageRotation_(0), mode_(Mode::Annotate), darkMode_(false),
      showGrid_(false), fillShapes_(false), currentZoom_(1.0),
      currentPen_(Qt::white, 3), eraserPen_(Qt::black, 10),
      screenshotSelectionRect_(nullptr), searchModel_(nullptr),
      searchBar_(nullptr), currentMatchIndex_(-1), totalMatchCount_(0),
      highlightedMatchPage_(-1), highlightedMatchIndexOnPage_(-1) {

  setupScene();

  // Initialize scene controller (single source of truth)
  sceneController_ = new SceneController(scene_, this);
  overlayManager_->setItemStore(sceneController_->itemStore());
  // Re-editing an existing text or diagram annotation changes the PDF's
  // annotations too (new ones are recorded when their editor closes).
  connect(sceneController_->itemStore(), &ItemStore::itemRegistered, this,
          [this](const ItemId &id) {
            QGraphicsItem *item = itemStore()->item(id);
            auto record = [this, id]() { recordTextEdit(id); };
            if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
              connect(text, &LatexTextItem::textChanged, this,
                      &PdfViewer::documentModified, Qt::UniqueConnection);
              connect(text, &LatexTextItem::textChanged, this, record);
            } else if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item)) {
              connect(mermaid, &MermaidTextItem::codeChanged, this,
                      &PdfViewer::documentModified, Qt::UniqueConnection);
              connect(mermaid, &MermaidTextItem::codeChanged, this, record);
            } else if (auto *onPath = dynamic_cast<TextOnPathItem *>(item)) {
              connect(onPath, &TextOnPathItem::textChanged, this, record);
              return;
            } else {
              return;
            }
            // Fonts and diagrams are sized for screen pixels but the scene is
            // in renderDpi_ pixels: unscaled, 14 pt text came out tiny on
            // the page.
            item->setScale(qreal(renderDpi_) / qMax(1, logicalDpiX()));
            // Text typed on a rotated page reads upright, as it was typed.
            item->setRotation(-pageRotation_);
          });

  // Initialize tool manager
  toolManager_ = new ToolManager(this, this);
  toolManager_->setActiveTool(ToolManager::ToolType::Pen);

  connect(scene_, &QGraphicsScene::selectionChanged, this,
          &PdfViewer::updateTransformHandles);

  // Connect document signals
  connect(document_.get(), &PdfDocument::documentLoaded, this, [this]() {
    overlayManager_->initialize(document_->pageCount());
    textRotation_.clear();
    fit_ = Fit::None;
    // Actual size until the panel has its size; then the page fills the width.
    currentZoom_ = actualSizeZoom();
    goToPage(0);
    applyViewTransform();
    verticalScrollBar()->setValue(verticalScrollBar()->minimum());
    emit pdfLoaded();
    emit zoomChanged(zoomLevel());
    // The panel only gets its size once shown (by the pdfLoaded handlers):
    // fit then, and again whenever that size changes.
    fit_ = Fit::Width;
    QTimer::singleShot(0, this, [this]() {
      if (fit_ == Fit::Width) {
        applyFit();
        verticalScrollBar()->setValue(verticalScrollBar()->minimum());
      }
    });
  });

  connect(document_.get(), &PdfDocument::errorOccurred, this,
          &PdfViewer::errorOccurred);

  // Initialize search model
  searchModel_ = new QPdfSearchModel(this);
  connect(document_.get(), &PdfDocument::documentLoaded, this,
          [this]() { searchModel_->setDocument(document_->document()); });
  // QPdfSearchModel fills in results asynchronously (in timer-driven
  // batches), so react to model updates rather than reading rowCount() once.
  connect(searchModel_, &QAbstractItemModel::rowsInserted, this,
          &PdfViewer::onSearchResultsChanged);
  connect(searchModel_, &QAbstractItemModel::modelReset, this,
          &PdfViewer::onSearchResultsChanged);

  // Colour / width / opacity also restyle the selection, and the tool panel
  // feeds the canvas too: once the user moves over to another drawing view,
  // the selection here must no longer follow along.
  connect(qApp, &QApplication::focusChanged, this,
          [this](QWidget *, QWidget *now) {
            if (qobject_cast<QGraphicsView *>(now) && now != this &&
                !isAncestorOf(now))
              scene_->clearSelection();
          });

  // QPdfSearchModel alone searches one page per 100 ms, so a match deep in a
  // large document showed "No results" for many seconds. Push it along.
  searchTimer_ = new QTimer(this);
  searchTimer_->setInterval(0);
  connect(searchTimer_, &QTimer::timeout, this, &PdfViewer::searchSomePages);

  // Initialize search bar
  searchBar_ = new SearchBar(tr("Find in PDF…"), viewport());
  connect(searchBar_, &SearchBar::searchTextChanged, this,
          &PdfViewer::performSearch);
  connect(searchBar_, &SearchBar::findNext, this, &PdfViewer::findNext);
  connect(searchBar_, &SearchBar::findPrevious, this, &PdfViewer::findPrevious);
  connect(searchBar_, &SearchBar::closed, this, &PdfViewer::closeSearch);
}

PdfViewer::~PdfViewer() {
  // Losing focus while being destroyed must not call back into this object.
  disconnect(qApp, nullptr, this, nullptr);
  // The handles look their item up: take them down before the items go.
  disconnect(scene_, nullptr, this, nullptr);
  removeTransformHandles();
  // Child QObjects die in creation order, and the scene was created before
  // the tool manager: tear the tools down first, or an unfinished Bezier /
  // text-on-path gesture would delete its preview items a second time.
  if (toolManager_) {
    if (Tool *tool = toolManager_->activeTool())
      tool->cancelGesture();
    delete toolManager_;
    toolManager_ = nullptr;
  }
}

void PdfViewer::setupScene() {
  setScene(scene_);
  setRenderHint(QPainter::Antialiasing);
  setRenderHint(QPainter::SmoothPixmapTransform);
  setRenderHint(QPainter::TextAntialiasing);
  setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
  setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
  setResizeAnchor(QGraphicsView::AnchorUnderMouse);
  setCacheMode(QGraphicsView::CacheBackground);
  setDragMode(QGraphicsView::NoDrag);
  setMouseTracking(true);
  setAcceptDrops(true);

  // Set initial background color based on dark mode setting
  if (darkMode_) {
    scene_->setBackgroundBrush(QColor(50, 50, 50)); // Dark gray background
  } else {
    scene_->setBackgroundBrush(QColor(240, 240, 240)); // Light gray background
  }

  currentPen_.setCapStyle(Qt::RoundCap);
  currentPen_.setJoinStyle(Qt::RoundJoin);
}

bool PdfViewer::openPdf(const QString &filePath) {
  // Check the file before dropping the current document: a damaged or locked
  // file must not throw away the open PDF and its annotations.
  QString password;
  {
    QPdfDocument probe;
    QPdfDocument::Error error = probe.load(filePath);
    while (error == QPdfDocument::Error::IncorrectPassword) {
      const QString name = QFileInfo(filePath).fileName();
      bool ok = false;
      password = QInputDialog::getText(
          window(), tr("Password Required"),
          (password.isEmpty() ? tr("\"%1\" is password protected. Password:")
                              : tr("Wrong password. Password for \"%1\":"))
              .arg(name),
          QLineEdit::Password, QString(), &ok);
      if (!ok)
        return false;
      probe.close(); // also forgets the previous password
      probe.setPassword(password);
      error = probe.load(filePath);
    }
    if (error != QPdfDocument::Error::None) {
      emit errorOccurred(PdfDocument::errorText(error, filePath));
      return false;
    }
  }
  closePdf();
  // Set first: loading announces pdfLoaded, whose listeners ask for the path.
  sourcePath_ = QFileInfo(filePath).canonicalFilePath();
  const bool ok = document_->load(filePath, password);
  if (!ok)
    sourcePath_.clear();
  return ok;
}

void PdfViewer::closePdf() {
  if (toolManager_) {
    // Discard – never commit – an in-progress gesture: the document it would
    // be drawn into is going away.
    if (Tool *tool = toolManager_->activeTool()) {
      tool->cancelGesture();
    }
    actionGroup_.reset(); // actions for items that are about to go away
    // Reset the tool's state but keep the one the user picked (the tool
    // panel still shows it; forcing Pen made the next PDF draw freehand).
    toolManager_->setActiveTool(toolManager_->activeToolType());
  }
  // Cancel any in-progress special tool gesture (the rubber band is not a
  // registered item, so the scene clear below would leave it behind).
  setScreenshotSelectionMode(false);
  leftButtonDown_ = false;
  ignoreUntilRelease_ = false;
  moveStartPositions_.clear();
  nudge_.reset();
  restyle_.reset();
  sourcePath_.clear();
  scene_->clearSelection(); // while the selected items still exist
  removeTransformHandles();
  resizeStart_.clear();
  textRotation_.clear();
  fit_ = Fit::None;

  // Remove page item
  if (pageItem_) {
    scene_->removeItem(pageItem_);
    delete pageItem_;
    pageItem_ = nullptr;
  }

  // Clear overlays and scene
  overlayManager_->clear();
  if (sceneController_) {
    sceneController_->clearAll();
  } else {
    scene_->clear();
  }

  document_->close();
  currentPage_ = 0;
  currentZoom_ = 1.0;
  pageRotation_ = 0; // never carry a rotation over to the next document
  resetTransform();
  // Drop search state bound to the old document so stale highlights can't
  // flash against the geometry of a newly opened document.
  closeSearch();
  if (undoRedoManager_) {
    // The history is shared with the canvas: drop only the PDF's actions.
    undoRedoManager_->clearOwnedBy(this);
  }

  emit pdfClosed();
}

bool PdfViewer::hasPdf() const {
  return document_->status() == PdfDocument::Status::Ready;
}

int PdfViewer::pageCount() const { return document_->pageCount(); }

void PdfViewer::goToPage(int pageIndex) {
  if (!hasPdf()) {
    return;
  }

  if (pageIndex < 0 || pageIndex >= pageCount()) {
    return;
  }

  const bool changedPage = pageIndex != currentPage_;
  const bool turned = changedPage && !navigatingForHistory_;
  if (turned) {
    // Commit an unfinished gesture while currentPage_ still names the page
    // it was drawn on; otherwise it would stay on screen and be filed under
    // the new page. (Not during undo/redo: history is committed up front.)
    commitActiveGesture();
  }

  currentPage_ = pageIndex;
  renderCurrentPage();

  // Show only the current page's overlay
  overlayManager_->showPage(currentPage_);
  if (changedPage)
    applyFit(); // pages can differ in size
  if (turned) { // a new page is read from its top left corner
    verticalScrollBar()->setValue(verticalScrollBar()->minimum());
    horizontalScrollBar()->setValue(horizontalScrollBar()->minimum());
  }

  emit pageChanged(currentPage_, pageCount());
  updateSearchHighlights();
}

void PdfViewer::nextPage() {
  if (currentPage_ < pageCount() - 1) {
    goToPage(currentPage_ + 1);
  }
}

void PdfViewer::previousPage() {
  if (currentPage_ > 0) {
    goToPage(currentPage_ - 1);
  }
}

void PdfViewer::firstPage() { goToPage(0); }

void PdfViewer::lastPage() { goToPage(pageCount() - 1); }

void PdfViewer::renderCurrentPage() {
  if (!hasPdf()) {
    return;
  }

  const int effectiveDpi = effectiveRenderDpi();
  QImage pageImage = document_->renderPage(currentPage_, effectiveDpi, false);
  if (pageImage.isNull()) {
    emit errorOccurred(tr("Failed to render page %1").arg(currentPage_ + 1));
    return;
  }

  // Create or update page item
  if (!pageItem_) {
    pageItem_ = new PdfPageItem();
    scene_->addItem(pageItem_);
  }

  pageItem_->setPageImage(pageImage);
  pageItem_->setInverted(darkMode_);
  pageItem_->setScale(static_cast<qreal>(renderDpi_) /
                      static_cast<qreal>(effectiveDpi));

  // Keep the scene in base-DPI coordinates so overlay items stay aligned
  // while the page pixmap can be rerendered at higher DPI for zoomed-in views.
  const qreal pageScale = pageItem_->scale();
  const QRectF pageRect(0, 0, pageImage.width() * pageScale,
                        pageImage.height() * pageScale);
  if (scene_->sceneRect() != pageRect)
    resetCachedContent(); // the page shadow is drawn into the cached background
  // Always set it: an implicit scene rect would grow with the annotations.
  scene_->setSceneRect(pageRect);
}

void PdfViewer::setToolType(ToolManager::ToolType toolType) {
  setScreenshotSelectionMode(false);
  // Switching tools mid-move would leave the move unrecorded.
  if (!moveStartPositions_.isEmpty())
    cancelDrag();

  // Set via tool manager
  toolManager_->setActiveTool(toolType);
  updateDragMode();
  updateCursor();

  scene_->clearSelection();
}

void PdfViewer::updateCursor() {
  if (specialTool_ != SpecialTool::None) {
    QGraphicsView::setCursor(Qt::CrossCursor);
  } else if (mode_ == Mode::View) {
    QGraphicsView::setCursor(Qt::ArrowCursor);
  } else if (Tool *tool = toolManager_->activeTool()) {
    QGraphicsView::setCursor(tool->cursor());
  }
}

/// Undo the cursor override of a finished view pan.
void PdfViewer::restoreViewportCursor() {
  if (mode_ == Mode::View && specialTool_ == SpecialTool::None)
    viewport()->setCursor(Qt::OpenHandCursor);
  else
    viewport()->unsetCursor();
}

void PdfViewer::updateDragMode() {
  // One place decides dragging from mode + special tool + active tool, so
  // switching any of them can't leave a stale mode (e.g. View mode that no
  // longer pans, or a Select tool without rubber-band selection).
  if (specialTool_ != SpecialTool::None) {
    setDragMode(QGraphicsView::NoDrag);
  } else if (mode_ == Mode::View) {
    setDragMode(QGraphicsView::ScrollHandDrag);
  } else if (toolManager_ && toolManager_->activeToolType() ==
                                 ToolManager::ToolType::Selection) {
    setDragMode(QGraphicsView::RubberBandDrag);
  } else {
    setDragMode(QGraphicsView::NoDrag);
  }
  // In View mode clicks must pan, never grab and move annotations.
  setInteractive(mode_ != Mode::View);
}

void PdfViewer::setScreenshotSelectionMode(bool enabled) {
  if (enabled == isScreenshotSelectionMode())
    return;
  specialTool_ = enabled ? SpecialTool::ScreenshotSelection : SpecialTool::None;
  // Leaving mid-drag (Escape) must not strand the selection rectangle.
  if (!enabled)
    removeScreenshotBand();
  // Restore cursor (and rubber-band dragging) from the current tool
  updateDragMode();
  updateCursor();
  updateTransformHandles();
}

void PdfViewer::removeScreenshotBand() {
  if (screenshotSelectionRect_) {
    if (screenshotSelectionRect_->scene())
      scene_->removeItem(screenshotSelectionRect_);
    delete screenshotSelectionRect_;
    screenshotSelectionRect_ = nullptr;
  }
}

void PdfViewer::setPenColor(const QColor &color) {
  QColor penColor = color;
  penColor.setAlpha(currentOpacity_);
  currentPen_.setColor(penColor);
  // Like the canvas, the colour also applies to the selected annotations
  // (keeping their translucency: the opacity control owns that).
  restyleSelection(QString(), [color](Style &style) {
    auto hue = [&color](QColor previous) {
      QColor result = color;
      result.setAlpha(previous.alpha());
      return result;
    };
    // A fill colour of its own is kept; one that follows the line, follows.
    const QColor fill = fillBaseColor(style.brush);
    const bool fillFollows = fill.rgb() == style.pen.color().rgb();
    if (style.text.isValid())
      style.text = hue(style.text);
    style.pen.setColor(hue(style.pen.color()));
    if (style.brush.style() != Qt::NoBrush && fillFollows)
      style.brush = makeFillBrush(style.brush.style(), hue(fill));
  });
}

void PdfViewer::setOpacity(int opacity) {
  currentOpacity_ = qBound(0, opacity, 255);
  QColor penColor = currentPen_.color();
  penColor.setAlpha(currentOpacity_);
  currentPen_.setColor(penColor);
  const int alpha = currentOpacity_;
  restyleSelection(QStringLiteral("opacity"), [alpha](Style &style) {
    // A highlighter must stay see-through.
    const int opacity = style.highlighter ? qMin(alpha, 96) : alpha;
    auto faded = [opacity](QColor c) {
      c.setAlpha(opacity);
      return c;
    };
    if (style.text.isValid())
      style.text = faded(style.text);
    style.pen.setColor(faded(style.pen.color()));
    if (style.brush.style() != Qt::NoBrush)
      setFillOpacity(style.brush, opacity);
  });
}

void PdfViewer::setPenWidth(int width) {
  currentPen_.setWidth(width);
  eraserPen_.setWidth(width * 2);
  restyleSelection(QStringLiteral("width"), [width](Style &style) {
    if (!style.text.isValid()) // text has no stroke
      style.pen.setWidthF(style.highlighter ? qMax(30.0, width * 3.0) : width);
  });
}

void PdfViewer::restyleSelection(const QString &kind,
                                 const std::function<void(Style &)> &change) {
  ItemStore *store = itemStore();
  if (!hasPdf() || !store || !selectionToolActive())
    return;

  auto read = [](QGraphicsItem *item, Style &style) {
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      style.text = text->textColor();
    else if (auto *onPath = dynamic_cast<TextOnPathItem *>(item))
      style.text = onPath->textColor();
    else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
      style.pen = shape->pen();
      style.brush = shape->brush();
      if (const auto *box = dynamic_cast<BoxItem *>(item))
        style.corner = box->cornerRadius();
    } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(item))
      style.pen = line->pen();
    else
      return false;
    return true;
  };
  auto write = [](QGraphicsItem *item, const Style &style) {
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      text->setTextColor(style.text);
    else if (auto *onPath = dynamic_cast<TextOnPathItem *>(item))
      onPath->setTextColor(style.text);
    else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
      shape->setPen(style.pen);
      shape->setBrush(style.brush);
      if (auto *box = dynamic_cast<BoxItem *>(item); box && style.corner >= 0)
        box->setCornerRadius(style.corner);
    } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(item))
      line->setPen(style.pen);
  };

  // Every styleable part of the selection, looking into groups (arrows).
  QList<Restyle::Part> parts;
  std::function<void(QGraphicsItem *, const ItemId &, bool)> collect =
      [&](QGraphicsItem *item, const ItemId &id, bool highlighter) {
        Style style;
        style.highlighter = highlighter;
        // The filled triangle of an arrow is not a shape of its own.
        bool arrowHead = false;
        if (dynamic_cast<QGraphicsPolygonItem *>(item) && item->parentItem())
          for (QGraphicsItem *sibling : item->parentItem()->childItems())
            arrowHead |= dynamic_cast<QGraphicsLineItem *>(sibling) != nullptr;
        style.strokeStyleable =
            !arrowHead && (dynamic_cast<QGraphicsRectItem *>(item) ||
                           dynamic_cast<QGraphicsEllipseItem *>(item) ||
                           dynamic_cast<QGraphicsPolygonItem *>(item) ||
                           dynamic_cast<QGraphicsLineItem *>(item));
        style.fillable =
            style.strokeStyleable && !dynamic_cast<QGraphicsLineItem *>(item);
        if (item->data(AppConstants::CurveDataKey).toBool())
          style.strokeStyleable = true;
        if (read(item, style)) {
          parts.append({id, item, style, style});
        } else {
          for (QGraphicsItem *child : item->childItems())
            collect(child, id, highlighter);
        }
      };
  for (QGraphicsItem *item : scene_->selectedItems()) {
    const ItemId id = store->idForItem(item);
    if (id.isValid())
      collect(item, id, item->data(AppConstants::HighlighterDataKey).toBool());
  }

  bool changed = false;
  for (Restyle::Part &part : parts) {
    change(part.after);
    if (!(part.after == part.before)) {
      changed = true;
      write(part.item, part.after);
    }
  }
  if (!changed)
    return;

  // Slider drags send many values: extend the previous step if it changed
  // the same parts and they still look the way it left them.
  bool extend = !kind.isEmpty() && restyle_ && restyle_->kind == kind &&
                restyle_->age.elapsed() < 800 &&
                restyle_->parts.size() == parts.size() && undoRedoManager_ &&
                !undoRedoManager_->canRedo();
  for (int i = 0; extend && i < parts.size(); ++i)
    extend = restyle_->parts.at(i).item == parts.at(i).item &&
             restyle_->parts.at(i).after == parts.at(i).before;
  if (extend) {
    for (int i = 0; i < parts.size(); ++i)
      restyle_->parts[i].after = parts.at(i).after;
    restyle_->age.restart();
    emit documentModified();
    return;
  }
  restyle_ = std::make_shared<Restyle>();
  restyle_->kind = kind;
  restyle_->parts = parts;
  restyle_->age.start();
  QPointer<ItemStore> guard = store;
  const std::shared_ptr<Restyle> state = restyle_;
  auto apply = [guard, state, write](bool after) {
    for (const Restyle::Part &part : state->parts)
      if (guard && guard->item(part.id))
        write(part.item, after ? part.after : part.before);
  };
  addAction(std::make_unique<CallbackAction>(
      tr("Change Style"), [apply]() { apply(false); },
      [apply]() { apply(true); }));
}

void PdfViewer::setUndoRedoManager(UndoRedoManager *manager) {
  undoRedoManager_ = manager;
  // Release parked undo snapshots when actions are discarded (see Canvas).
  if (manager) {
    QPointer<ItemStore> storeGuard = itemStore();
    manager->addDiscardListener([storeGuard](const ItemId &id) {
      if (storeGuard && !storeGuard->contains(id)) {
        storeGuard->discardSnapshot(id);
      }
    });
  }
}

bool PdfViewer::selectionToolActive() const {
  Tool *tool = toolManager_ ? toolManager_->activeTool() : nullptr;
  return tool && mode_ != Mode::View &&
         (tool->usesRubberBandSelection() ||
          toolManager_->activeToolType() ==
              ToolManager::ToolType::LassoSelection);
}

void PdfViewer::setFilledShapes(bool filled) {
  if (fillShapes_ == filled)
    return;
  fillShapes_ = filled;
  applyShapeFill();
}

void PdfViewer::setRoundedCorners(bool rounded) {
  const qreal radius = rounded ? BoxItem::kRounded : 0.0;
  scene_->setProperty("cornerRadius", radius);
  restyleSelection(QString(), [radius](Style &style) {
    if (style.corner >= 0)
      style.corner = radius;
  });
}

void PdfViewer::setShapeFillColor(const QColor &color) {
  shapeFill_ = color;
  if (color.isValid())
    fillShapes_ = true; // picking a fill colour means "fill them"
  applyShapeFill();
}

void PdfViewer::applyShapeFill() {
  restyleSelection(QString(), [this](Style &style) {
    if (!style.fillable)
      return;
    const QColor fill = shapeFill_.isValid() ? shapeFill_ : style.pen.color();
    style.brush = fillShapes_ ? makeFillBrush(fillStyle_, fill) : QBrush();
  });
}

void PdfViewer::setStrokeStyle(Qt::PenStyle style) {
  // Shape tools read it from the scene they draw into.
  scene_->setProperty("strokeStyle", static_cast<int>(style));
  restyleSelection(QString(), [style](Style &s) {
    if (s.strokeStyleable)
      Tool::applyStrokeStyle(s.pen, style);
  });
}

void PdfViewer::setTextSize(int pointSize) {
  const int size = qBound(0, pointSize, 400);
  scene_->setProperty("textPointSize", size);
  ItemStore *store = itemStore();
  if (!hasPdf() || !store || size == 0 || !selectionToolActive())
    return;
  auto composite = std::make_unique<CompositeAction>();
  QPointer<ItemStore> guard = store;
  for (QGraphicsItem *item : selectedAnnotations()) {
    auto *text = dynamic_cast<LatexTextItem *>(item);
    if (!text)
      continue;
    const ItemId id = store->idForItem(item);
    const QFont before = text->font();
    QFont after = before;
    after.setPointSize(size);
    if (after == before)
      continue;
    auto apply = [guard, id](const QFont &font) {
      if (auto *target =
              guard ? dynamic_cast<LatexTextItem *>(guard->item(id)) : nullptr)
        target->setFont(font);
    };
    apply(after);
    composite->addAction(std::make_unique<CallbackAction>(
        tr("Text Size"), [apply, before]() { apply(before); },
        [apply, after]() { apply(after); }));
  }
  if (!composite->isEmpty())
    addAction(std::move(composite));
  updateTransformHandles();
}

void PdfViewer::setFillStyle(Qt::BrushStyle style, bool applyToSelection) {
  fillStyle_ = style;
  if (!applyToSelection)
    return;
  restyleSelection(QString(), [style](Style &part) {
    if (part.fillable && part.brush.style() != Qt::NoBrush)
      part.brush = makeFillBrush(style, fillBaseColor(part.brush));
  });
}

QBrush PdfViewer::currentBrush() const {
  // The bucket always uses the line colour, even with a separate shape fill.
  const bool bucket = toolManager_ && toolManager_->activeToolType() ==
                                         ToolManager::ToolType::Fill;
  const QColor fill =
      !bucket && shapeFill_.isValid() ? shapeFill_ : currentPen_.color();
  return makeFillBrush(fillStyle_, fill);
}

void PdfViewer::setDarkMode(bool enabled) {
  if (darkMode_ != enabled) {
    darkMode_ = enabled;
    if (pageItem_) {
      pageItem_->setInverted(darkMode_);
    }
    // Update scene background based on dark mode
    if (darkMode_) {
      scene_->setBackgroundBrush(QColor(50, 50, 50)); // Dark gray background
    } else {
      scene_->setBackgroundBrush(
          QColor(240, 240, 240)); // Light gray background
    }
    resetCachedContent();
    viewport()->update();
    emit darkModeChanged(darkMode_);
  }
}

void PdfViewer::setRenderDpi(int dpi) {
  if (renderDpi_ != dpi) {
    renderDpi_ = dpi;
    if (hasPdf()) {
      document_->clearCache();
      renderCurrentPage();
    }
  }
}

void PdfViewer::zoomIn() { applyZoom(ZOOM_FACTOR); }

void PdfViewer::zoomOut() { applyZoom(1.0 / ZOOM_FACTOR); }

void PdfViewer::applyViewTransform() {
  // Rotation lives in the view transform, not in the page bitmap, so the
  // page and its annotations (both in scene coordinates) rotate together
  // and search highlights / export stay in unrotated page space.
  resetTransform();
  rotate(pageRotation_);
  scale(currentZoom_, currentZoom_);
  updateTransformHandles(); // they keep their size on screen
}

qreal PdfViewer::actualSizeZoom() const {
  // The scene is in renderDpi_ pixels; the screen shows logicalDpiX()
  // pixels per inch. 100% means the page at its real (printed) size, as
  // in other PDF viewers, not "one scene pixel per screen pixel" (which
  // showed the page at 150/96 = 156% while claiming 100%).
  return static_cast<qreal>(qMax(1, logicalDpiX())) /
         static_cast<qreal>(qMax(1, renderDpi_));
}

double PdfViewer::zoomLevel() const {
  return currentZoom_ / actualSizeZoom() * 100.0;
}

void PdfViewer::zoomReset() {
  fit_ = Fit::None;
  currentZoom_ = actualSizeZoom();
  renderCurrentPage();
  applyViewTransform();
  emit zoomChanged(zoomLevel());
}

void PdfViewer::setZoomPercent(double zoomPercent) {
  // The minimum is 10% of the printed size, not 10% of the rendered bitmap.
  fit_ = Fit::None;
  const double actualSize = actualSizeZoom();
  currentZoom_ = qBound(MIN_ZOOM * actualSize, zoomPercent / 100.0 * actualSize,
                        MAX_ZOOM);
  renderCurrentPage();
  applyViewTransform();
  emit zoomChanged(zoomLevel());
}

void PdfViewer::fitToWidth() {
  if (!hasPdf() || !pageItem_)
    return;
  fit_ = Fit::Width;
  applyFit();
}

void PdfViewer::fitToPage() {
  if (!hasPdf() || !pageItem_)
    return;
  fit_ = Fit::Page;
  applyFit();
}

void PdfViewer::applyFit() {
  if (fit_ == Fit::None || !hasPdf() || !pageItem_) {
    return;
  }

  QRectF page = pageItem_->sceneBoundingRect();
  if (page.isEmpty()) {
    return;
  }
  if (pageRotation_ % 180 != 0) // a quarter turn swaps the page's sides
    page = page.transposed();

  // Measured as if there were no scroll bars: a result that depended on
  // whether one happens to be shown would flip back and forth.
  const QSize room = maximumViewportSize();
  const double width = room.width() - 20; // Margin
  const double height = room.height() - 20;
  if (width <= 0 || height <= 0)
    return;
  double scale = width / page.width();
  if (fit_ == Fit::Page)
    scale = qMin(scale, height / page.height());
  else if (page.height() * scale > room.height())
    scale = (width - verticalScrollBar()->sizeHint().width()) / page.width();

  currentZoom_ = qBound(MIN_ZOOM, scale, MAX_ZOOM);
  renderCurrentPage();
  applyViewTransform();
  emit zoomChanged(zoomLevel());
}

void PdfViewer::rotatePageLeft() {
  const QPointF center = mapToScene(viewport()->rect().center());
  pageRotation_ = (pageRotation_ - 90 + 360) % 360;
  applyViewTransform();
  applyFit();
  centerOn(center); // keep looking at the same spot
}

void PdfViewer::rotatePageRight() {
  const QPointF center = mapToScene(viewport()->rect().center());
  pageRotation_ = (pageRotation_ + 90) % 360;
  applyViewTransform();
  applyFit();
  centerOn(center);
}

void PdfViewer::setMode(Mode mode) {
  if (mode_ != mode) {
    // Nothing may stay half-done in a mode that cannot finish it.
    commitActiveGesture();
    mode_ = mode;
    updateDragMode();
    updateCursor();
    updateTransformHandles();
    emit modeChanged(mode_);
  }
}

void PdfViewer::applyZoom(double factor) {
  double newZoom = currentZoom_ * factor;
  if (newZoom > MAX_ZOOM || newZoom < MIN_ZOOM * actualSizeZoom()) {
    return;
  }
  fit_ = Fit::None;
  currentZoom_ = newZoom;
  renderCurrentPage();
  scale(factor, factor);
  updateTransformHandles();
  emit zoomChanged(zoomLevel());
}

int PdfViewer::effectiveRenderDpi() const {
  const double zoomMultiplier = qMax(1.0, currentZoom_);
  int dpi = static_cast<int>(std::ceil(renderDpi_ * zoomMultiplier));
  dpi = qBound(renderDpi_, dpi, MAX_RENDER_DPI);
  // Bound the page bitmap itself: a large page at a high zoom would need
  // several GB for the render plus its flattened and inverted copies.
  if (document_ && hasPdf()) {
    const QSizeF points = document_->pageSize(currentPage_);
    if (!points.isEmpty()) {
      constexpr double kMaxPagePixels = 64e6;
      const double inches = (points.width() / 72.0) * (points.height() / 72.0);
      const int budgetDpi =
          static_cast<int>(std::sqrt(kMaxPagePixels / qMax(inches, 1e-6)));
      dpi = qMax(renderDpi_, qMin(dpi, budgetDpi));
    }
  }
  return dpi;
}

void PdfViewer::toggleGrid() {
  showGrid_ = !showGrid_;
  viewport()->update();
  scene_->invalidate(scene_->sceneRect(), QGraphicsScene::BackgroundLayer);
}

void PdfViewer::undo() {
  if (undoRedoManager_) {
    undoRedoManager_->undo();
    return;
  }

  if (!hasPdf()) {
    return;
  }

  auto *undoStack = overlayManager_->undoStack(currentPage_);
  auto *redoStack = overlayManager_->redoStack(currentPage_);

  if (undoStack && redoStack && !undoStack->empty()) {
    std::unique_ptr<Action> action = std::move(undoStack->back());
    undoStack->pop_back();
    action->undo();
    redoStack->push_back(std::move(action));
  }
}

void PdfViewer::redo() {
  if (undoRedoManager_) {
    undoRedoManager_->redo();
    return;
  }

  if (!hasPdf()) {
    return;
  }

  auto *undoStack = overlayManager_->undoStack(currentPage_);
  auto *redoStack = overlayManager_->redoStack(currentPage_);

  if (undoStack && redoStack && !redoStack->empty()) {
    std::unique_ptr<Action> action = std::move(redoStack->back());
    redoStack->pop_back();
    action->redo();
    undoStack->push_back(std::move(action));
  }
}

bool PdfViewer::canUndo() const {
  if (undoRedoManager_) {
    return undoRedoManager_->canUndo();
  }
  return hasPdf() && overlayManager_->canUndo(currentPage_);
}

bool PdfViewer::canRedo() const {
  if (undoRedoManager_) {
    return undoRedoManager_->canRedo();
  }
  return hasPdf() && overlayManager_->canRedo(currentPage_);
}

void PdfViewer::addDrawAction(QGraphicsItem *item) {
  if (!hasPdf()) {
    return;
  }

  ItemStore *store = itemStore();
  ItemId itemId;
  if (store && item) {
    itemId = store->idForItem(item);
    if (!itemId.isValid()) {
      itemId = registerItem(item);
    }
  }

  if (item) {
    if (darkMode_)
      item->setData(kDarkInkKey, true);
    if (toolManager_->activeToolType() == ToolManager::ToolType::Highlighter &&
        dynamic_cast<QGraphicsPathItem *>(item))
      item->setData(AppConstants::HighlighterDataKey, true);
    // From now on, edits of a text annotation are undo steps of their own.
    if (auto *object = item->toGraphicsObject())
      object->setProperty(kEditText, annotationText(item));
  }

  // The action shows this page again before it is replayed (see addAction).
  const int pageIndex = currentPage_;
  auto onAdd = [this, pageIndex](QGraphicsItem *added) {
    if (overlayManager_ && added)
      overlayManager_->addItemToPage(pageIndex, added);
  };
  auto onRemove = [this, pageIndex](QGraphicsItem *removed) {
    if (overlayManager_ && removed)
      overlayManager_->removeItemFromPage(pageIndex, removed);
  };

  if (store && itemId.isValid()) {
    addAction(std::make_unique<DrawAction>(itemId, store, onAdd, onRemove));
  } else {
    qWarning() << "Cannot create DrawAction without ItemStore";
  }
  overlayManager_->addItemToPage(currentPage_, item);
  emit documentModified();
}

void PdfViewer::deleteSelectedItems() {
  if (!hasPdf() || !scene_)
    return;
  const QList<QGraphicsItem *> selected = scene_->selectedItems();
  const bool ownGroup = !actionGroup_;
  beginActionGroup(); // one Ctrl+Z brings the whole selection back
  for (QGraphicsItem *item : selected) {
    if (!item || item->parentItem() || item == pageItem_ ||
        item == screenshotSelectionRect_)
      continue;
    addDeleteAction(item);
    if (sceneController_) {
      sceneController_->removeItem(item, true); // keep for undo
    } else {
      scene_->removeItem(item);
      onItemRemoved(item);
    }
  }
  if (ownGroup)
    endActionGroup();
}

void PdfViewer::selectAll() {
  if (!hasPdf() || !overlayManager_)
    return;
  scene_->clearSelection();
  if (PdfPageOverlay *overlay = overlayManager_->overlay(currentPage_)) {
    for (QGraphicsItem *item : overlay->items()) {
      if (item)
        item->setSelected(true);
    }
  }
}

void PdfViewer::addDeleteAction(QGraphicsItem *item) {
  if (!hasPdf()) {
    return;
  }

  ItemStore *store = itemStore();
  ItemId itemId;
  if (store && item) {
    itemId = store->idForItem(item);
    if (!itemId.isValid()) {
      itemId = registerItem(item);
    }
  }

  int pageIndex = -1;
  if (overlayManager_) {
    pageIndex = overlayManager_->findPageForItem(item);
  }
  if (pageIndex < 0) {
    pageIndex = currentPage_;
  }

  auto onAdd = [this, pageIndex](QGraphicsItem *added) {
    if (overlayManager_ && added)
      overlayManager_->addItemToPage(pageIndex, added);
  };
  auto onRemove = [this, pageIndex](QGraphicsItem *removed) {
    if (overlayManager_ && removed)
      overlayManager_->removeItemFromPage(pageIndex, removed);
  };

  if (store && itemId.isValid()) {
    addAction(std::make_unique<DeleteAction>(itemId, store, onAdd, onRemove));
  } else {
    qWarning() << "Cannot create DeleteAction without ItemStore";
  }
}

void PdfViewer::commitActiveGesture() {
  if (!toolManager_)
    return;
  // History replayed under a drag records on release and drops the redo
  // stack, losing what was just undone: abandon the drag first.
  cancelDrag();
  finishInlineEditors();
  if (Tool *tool = toolManager_->activeTool()) {
    tool->deactivate();
    tool->activate();
  }
}

bool PdfViewer::hasDragInProgress() const {
  if (screenshotSelectionRect_)
    return true;
  if (handles_ && handles_->isTransforming())
    return true;
  if (!leftButtonDown_ || ignoreUntilRelease_ || !toolManager_)
    return false;
  switch (toolManager_->activeToolType()) {
  case ToolManager::ToolType::Pen:
  case ToolManager::ToolType::Highlighter:
  case ToolManager::ToolType::Eraser:
  case ToolManager::ToolType::Line:
  case ToolManager::ToolType::Arrow:
  case ToolManager::ToolType::Rectangle:
  case ToolManager::ToolType::Circle:
  case ToolManager::ToolType::LassoSelection:
    return true;
  case ToolManager::ToolType::Selection:
    return !moveStartPositions_.isEmpty();
  default:
    return false;
  }
}

bool PdfViewer::cancelDrag() {
  if (!hasDragInProgress())
    return false;
  ignoreUntilRelease_ = true;
  if (screenshotSelectionRect_) {
    removeScreenshotBand();
    return true;
  }
  if (handles_ && handles_->isTransforming()) {
    for (const ShapeState &state : std::as_const(resizeStart_))
      if (QGraphicsItem *item = itemStore()->item(state.id))
        state.applyTo(item);
    resizeStart_.clear();
    removeTransformHandles(); // still thinks it is being dragged
    updateTransformHandles();
    return true;
  }
  if (!moveStartPositions_.isEmpty()) {
    for (auto it = moveStartPositions_.cbegin();
         it != moveStartPositions_.cend(); ++it)
      if (QGraphicsItem *item = itemStore()->item(it.key()))
        item->setPos(it.value());
    moveStartPositions_.clear();
    if (QGraphicsItem *grabber = scene_->mouseGrabberItem())
      grabber->ungrabMouse(); // or Qt keeps dragging it
    return true;
  }
  if (actionGroup_) { // what this eraser drag already removed
    const std::unique_ptr<CompositeAction> erased = std::move(actionGroup_);
    erased->undo();
  }
  if (Tool *tool = toolManager_->activeTool()) {
    tool->deactivate(); // discards the half-drawn item
    tool->activate();
  }
  return true;
}

void PdfViewer::beginActionGroup() {
  if (!actionGroup_)
    actionGroup_ = std::make_unique<CompositeAction>();
}

void PdfViewer::endActionGroup() {
  if (!actionGroup_)
    return;
  std::unique_ptr<CompositeAction> group = std::move(actionGroup_);
  if (!group->isEmpty())
    addAction(std::move(group));
}

void PdfViewer::addAction(std::unique_ptr<Action> action) {
  if (!hasPdf()) {
    return;
  }
  if (actionGroup_) {
    actionGroup_->addAction(std::move(action)); // counted when pushed
    return;
  }

  if (undoRedoManager_) {
    auto showPage = [viewer = QPointer<PdfViewer>(this),
                     page = currentPage_]() {
      if (viewer && viewer->currentPage_ != page) {
        const QScopedValueRollback<bool> history(viewer->navigatingForHistory_,
                                                 true);
        viewer->goToPage(page);
      }
    };
    auto replayed = [viewer = QPointer<PdfViewer>(this),
                     page = currentPage_]() {
      if (!viewer)
        return;
      // Undone moves and resizes change no selection, so say so ourselves.
      viewer->updateTransformHandles();
      emit viewer->annotationsChanged(page);
    };
    undoRedoManager_->push(
        std::make_unique<PageAction>(std::move(action), showPage, replayed),
        this);
  } else {
    if (auto *undoStack = overlayManager_->undoStack(currentPage_)) {
      undoStack->push_back(std::move(action));
    }
    clearRedoStack();
  }
  emit documentModified();
}

void PdfViewer::onItemRemoved(QGraphicsItem *item) {
  if (!overlayManager_ || !item)
    return;
  int pageIndex = overlayManager_->findPageForItem(item);
  if (pageIndex >= 0) {
    overlayManager_->removeItemFromPage(pageIndex, item);
  }
}

void PdfViewer::recordTextEdit(const ItemId &id) {
  QGraphicsItem *item = itemStore()->item(id);
  QGraphicsObject *object = item ? item->toGraphicsObject() : nullptr;
  if (!object || !object->property(kEditText).isValid())
    return; // still being created: that is the draw action
  const QString oldText = object->property(kEditText).toString();
  const QString newText = annotationText(item);
  if (oldText == newText)
    return;
  object->setProperty(kEditText, newText);

  QPointer<ItemStore> store = itemStore();
  auto apply = [store, id](const QString &value) {
    QGraphicsItem *target = store ? store->item(id) : nullptr;
    if (!target)
      return;
    if (QGraphicsObject *o = target->toGraphicsObject())
      o->setProperty(kEditText, value);
    if (auto *text = dynamic_cast<LatexTextItem *>(target))
      text->setText(value);
    else if (auto *mermaid = dynamic_cast<MermaidTextItem *>(target))
      mermaid->setMermaidCode(value);
    else if (auto *onPath = dynamic_cast<TextOnPathItem *>(target))
      onPath->setText(value);
  };
  // Clearing the text deletes the annotation; an empty one is invisible.
  const bool cleared = newText.trimmed().isEmpty() && !actionGroup_;
  if (cleared)
    beginActionGroup();
  addAction(std::make_unique<CallbackAction>(
      tr("Edit Text"), [apply, oldText]() { apply(oldText); },
      [apply, newText]() { apply(newText); }));
  if (cleared) {
    addDeleteAction(item);
    sceneController_->removeItem(item, true);
    endActionGroup();
  }
}

void PdfViewer::clearRedoStack() {
  if (!undoRedoManager_ && hasPdf()) {
    if (auto *redoStack = overlayManager_->redoStack(currentPage_)) {
      redoStack->clear();
    }
  }
}

bool PdfViewer::exportAnnotatedPdf(const QString &filePath) {
  if (!hasPdf()) {
    return false;
  }

  // The source document is read lazily while pages are rendered, so writing
  // over it would truncate it mid-export. Never allow that.
  if (!sourcePath_.isEmpty() &&
      QFileInfo(filePath).canonicalFilePath() == sourcePath_) {
    return false;
  }

  // Written to a temporary file and moved into place on success, so a failed
  // export never leaves a truncated or half-written PDF behind.
  QSaveFile outFile(filePath);
  if (!outFile.open(QIODevice::WriteOnly)) {
    return false;
  }
  bool renderedAllPages = true;

  // Pages come out the way they are being viewed, rotation included.
  const bool quarterTurn = pageRotation_ % 180 != 0;
  auto outputSize = [this, quarterTurn](int page) {
    const QSizeF points = document_->pageSize(page);
    return quarterTurn ? points.transposed() : points;
  };

  QPdfWriter pdfWriter(&outFile);
  const QSizeF firstPagePoints = outputSize(0);
  pdfWriter.setPageSize(firstPagePoints.isEmpty()
                            ? QPageSize(QPageSize::A4)
                            : QPageSize(firstPagePoints, QPageSize::Point));
  pdfWriter.setPageMargins(QMarginsF(0, 0, 0, 0));
  pdfWriter.setTitle("Annotated PDF Export");
  pdfWriter.setCreator("FullScreen Pencil Draw");
  pdfWriter.setResolution(renderDpi_);

  QPainter painter(&pdfWriter);
  if (!painter.isActive()) {
    // Failed to open the target file (bad path / permissions)
    outFile.cancelWriting();
    return false;
  }
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  painter.setRenderHint(QPainter::TextAntialiasing);

  QGuiApplication::setOverrideCursor(Qt::WaitCursor);

  for (int i = 0; i < pageCount(); ++i) {
    if (i > 0) {
      // Keep each page's own size/orientation instead of forcing A4.
      const QSizeF pagePoints = outputSize(i);
      if (!pagePoints.isEmpty()) {
        pdfWriter.setPageSize(QPageSize(pagePoints, QPageSize::Point));
      }
      pdfWriter.newPage();
    }

    // Render the page itself; dark mode is only a viewing aid and must not
    // end up inverted in the exported document. Rendered finer than the
    // screen's scene resolution so text stays sharp when zoomed or printed.
    const QSizeF points = document_->pageSize(i);
    const double inches = (points.width() / 72.0) * (points.height() / 72.0);
    const int budgetDpi =
        static_cast<int>(std::sqrt(64e6 / qMax(inches, 1e-6)));
    QImage pageImage = document_->renderPage(
        i, qMax(renderDpi_, qMin(EXPORT_DPI, budgetDpi)), false);
    if (pageImage.isNull()) {
      renderedAllPages = false; // never present a blank page as exported
      continue;
    }
    // The page in scene coordinates, where the annotations live.
    const QSizeF sceneSize = points * (renderDpi_ / 72.0);
    const QSizeF turned = quarterTurn ? sceneSize.transposed() : sceneSize;

    // Calculate scale to fit page. Use the writer's current layout: the
    // painter's viewport keeps the first page's size after a page-size
    // change.
    const QRectF pageRect =
        pdfWriter.pageLayout().paintRectPixels(pdfWriter.resolution());
    const double scale = qMin(pageRect.width() / turned.width(),
                              pageRect.height() / turned.height());

    // Centred, and turned about the middle.
    painter.save();
    painter.translate(pageRect.width() / 2.0, pageRect.height() / 2.0);
    painter.rotate(pageRotation_);
    painter.scale(scale, scale);
    painter.translate(-sceneSize.width() / 2.0, -sceneSize.height() / 2.0);

    // Draw PDF background, then the annotations on top of it
    drawPageImage(painter, QRectF(QPointF(0, 0), sceneSize), pageImage);
    paintAnnotations(&painter, i, /*onPaper=*/true);

    painter.restore();
  }

  const bool painted = painter.isActive();
  painter.end();
  QGuiApplication::restoreOverrideCursor();

  if (!painted || !renderedAllPages) {
    outFile.cancelWriting();
    return false;
  }
  return outFile.commit();
}

void PdfViewer::paintAnnotations(QPainter *painter, int pageIndex,
                                 bool onPaper) {
  auto *overlay = overlayManager_->overlay(pageIndex);
  if (!overlay)
    return;
  const QList<QGraphicsItem *> items = overlay->items();
  const QSet<QGraphicsItem *> onPage(items.cbegin(), items.cend());
  const QList<QGraphicsItem *> stacked = scene_->items(Qt::AscendingOrder);

  // Only the displayed page's annotations are visible, and hidden items are
  // not painted: show those of another page while drawing them.
  QList<QGraphicsItem *> shown;
  for (QGraphicsItem *item : stacked) {
    if (onPage.contains(item) && !item->isVisible()) {
      item->setVisible(true);
      shown.append(item);
    }
  }
  // Children are included, so grouped items such as arrows are painted too.
  const QTransform pageTransform = painter->worldTransform();
  for (QGraphicsItem *item : stacked) {
    if (!onPage.contains(item))
      continue;
    if (onPaper && item->data(kDarkInkKey).toBool() &&
        paintInvertedIfPale(painter, item, pageTransform))
      continue;
    paintItemTree(painter, item, pageTransform, /*paintSelection=*/false);
  }
  for (QGraphicsItem *item : std::as_const(shown))
    item->setVisible(false);
}

QImage PdfViewer::renderAnnotatedPage(int pageIndex, int dpi) {
  if (!hasPdf() || pageIndex < 0 || pageIndex >= pageCount())
    return QImage();
  QImage image = document_->renderPage(pageIndex, dpi, darkMode_);
  if (image.isNull())
    return image;
  image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  QPainter painter(&image);
  painter.setRenderHints(QPainter::Antialiasing |
                         QPainter::SmoothPixmapTransform |
                         QPainter::TextAntialiasing);
  painter.scale(qreal(dpi) / renderDpi_, qreal(dpi) / renderDpi_);
  paintAnnotations(&painter, pageIndex, /*onPaper=*/false);
  return image;
}

bool PdfViewer::hasSelectableText() const {
  for (int i = 0; i < pageCount(); ++i)
    if (!document_->document()->getAllText(i).text().trimmed().isEmpty())
      return true;
  return false;
}

void PdfViewer::drawBackground(QPainter *painter, const QRectF &rect) {
  QGraphicsView::drawBackground(painter, rect);

  // Draw subtle shadow around the PDF page for visual hierarchy
  if (pageItem_ && !pageItem_->pixmap().isNull()) {
    QRectF pageRect = pageItem_->sceneBoundingRect();

    // Draw shadow layers for depth effect
    painter->save();
    painter->setPen(Qt::NoPen);

    // Outer shadow
    QRectF shadowRect1 = pageRect.adjusted(-8, -8, 8, 8);
    painter->setBrush(QColor(0, 0, 0, 20));
    painter->drawRoundedRect(shadowRect1, 4, 4);

    // Middle shadow
    QRectF shadowRect2 = pageRect.adjusted(-4, -4, 4, 4);
    painter->setBrush(QColor(0, 0, 0, 35));
    painter->drawRoundedRect(shadowRect2, 2, 2);

    // Inner shadow
    QRectF shadowRect3 = pageRect.adjusted(-2, -2, 2, 2);
    painter->setBrush(QColor(0, 0, 0, 50));
    painter->drawRoundedRect(shadowRect3, 1, 1);

    painter->restore();
  }

  if (showGrid_) {
    painter->setPen(QPen(QColor(80, 80, 80), 0.5));
    qreal left = int(rect.left()) - (int(rect.left()) % GRID_SIZE);
    qreal top = int(rect.top()) - (int(rect.top()) % GRID_SIZE);
    QVector<QLineF> lines;
    for (qreal x = left; x < rect.right(); x += GRID_SIZE) {
      lines.append(QLineF(x, rect.top(), x, rect.bottom()));
    }
    for (qreal y = top; y < rect.bottom(); y += GRID_SIZE) {
      lines.append(QLineF(rect.left(), y, rect.right(), y));
    }
    painter->drawLines(lines);
  }
}

QGraphicsItem *PdfViewer::openEditorAt(const QPoint &viewPos) const {
  // The inline editor is a proxy-widget child, so walk up to its owner.
  QGraphicsItem *hit = itemAt(viewPos);
  while (hit && !dynamic_cast<LatexTextItem *>(hit) &&
         !dynamic_cast<MermaidTextItem *>(hit))
    hit = hit->parentItem();
  auto *text = dynamic_cast<LatexTextItem *>(hit);
  auto *mermaid = dynamic_cast<MermaidTextItem *>(hit);
  return (text && text->isEditing()) || (mermaid && mermaid->isEditing())
             ? hit
             : nullptr;
}

void PdfViewer::commitPendingEdits() {
  finishInlineEditors();
  if (toolManager_) {
    if (Tool *tool = toolManager_->activeTool())
      if (tool->hasActiveGesture())
        tool->finishGesture();
  }
}

void PdfViewer::finishInlineEditors() {
  if (!scene_)
    return;
  // Collect first: finishing a still-empty new item removes it.
  QList<QPointer<QGraphicsObject>> editing;
  for (QGraphicsItem *item : scene_->items()) {
    if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
      if (text->isEditing())
        editing.append(text);
    } else if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item)) {
      if (mermaid->isEditing())
        editing.append(mermaid);
    }
  }
  for (const QPointer<QGraphicsObject> &obj : editing) {
    if (auto *text = qobject_cast<LatexTextItem *>(obj.data()))
      text->finishEditing();
    else if (auto *mermaid = qobject_cast<MermaidTextItem *>(obj.data()))
      mermaid->finishEditing();
  }
}

bool PdfViewer::isTyping() const {
  // A text item keeps scene focus after editing ends, so focus alone does
  // not mean the user is typing.
  for (QGraphicsItem *item = scene_->focusItem(); item;
       item = item->parentItem()) {
    if (auto *text = dynamic_cast<LatexTextItem *>(item))
      return text->isEditing();
    if (auto *mermaid = dynamic_cast<MermaidTextItem *>(item))
      return mermaid->isEditing();
    if (dynamic_cast<QGraphicsProxyWidget *>(item) && !item->parentItem())
      return true;
  }
  return false;
}

QGraphicsItem *PdfViewer::annotationAt(const QPoint &viewPos) const {
  for (QGraphicsItem *hit : items(viewPos)) {
    QGraphicsItem *top = hit->topLevelItem();
    if (top != pageItem_ && (top->flags() & QGraphicsItem::ItemIsSelectable) &&
        overlayManager_->findPageForItem(top) == currentPage_)
      return top;
  }
  return nullptr;
}

QPoint PdfViewer::snapToAnnotation(const QPoint &viewPos) const {
  for (int r = 0; r <= 5; ++r) {
    for (const QPoint &d :
         {QPoint(0, r), QPoint(0, -r), QPoint(r, 0), QPoint(-r, 0),
          QPoint(r, r), QPoint(-r, -r), QPoint(r, -r), QPoint(-r, r)}) {
      if (annotationAt(viewPos + d))
        return viewPos + d;
    }
  }
  return viewPos;
}

QPointF PdfViewer::constrainedPoint(const QPointF &point,
                                    Qt::KeyboardModifiers modifiers) const {
  if (!(modifiers & Qt::ShiftModifier) || !leftButtonDown_)
    return point;
  switch (toolManager_->activeToolType()) {
  case ToolManager::ToolType::Line:
  case ToolManager::ToolType::Arrow: {
    QLineF line(dragStartScene_, point); // snap to 15 degree steps
    line.setAngle(qRound(line.angle() / 15.0) * 15.0);
    return line.p2();
  }
  case ToolManager::ToolType::Rectangle:
  case ToolManager::ToolType::Circle: {
    const QPointF delta = point - dragStartScene_;
    const qreal side = qMax(qAbs(delta.x()), qAbs(delta.y()));
    return dragStartScene_ + QPointF(std::copysign(side, delta.x()),
                                     std::copysign(side, delta.y()));
  }
  default:
    return point;
  }
}

bool PdfViewer::drawsOnPage() const {
  switch (toolManager_->activeToolType()) {
  case ToolManager::ToolType::Pen:
  case ToolManager::ToolType::Highlighter:
  case ToolManager::ToolType::Line:
  case ToolManager::ToolType::Arrow:
  case ToolManager::ToolType::Rectangle:
  case ToolManager::ToolType::Circle:
  case ToolManager::ToolType::Text:
  case ToolManager::ToolType::Fill:
  case ToolManager::ToolType::Mermaid:
  case ToolManager::ToolType::Bezier:
  case ToolManager::ToolType::TextOnPath:
    return true;
  default:
    return false;
  }
}

QPointF PdfViewer::onPage(const QPointF &point) const {
  if (!pageItem_ || !drawsOnPage())
    return point;
  const QRectF page = scene_->sceneRect();
  return QPointF(qBound(page.left(), point.x(), page.right()),
                 qBound(page.top(), point.y(), page.bottom()));
}

QList<QGraphicsItem *> PdfViewer::selectedAnnotations() const {
  QList<QGraphicsItem *> result;
  ItemStore *store = itemStore();
  if (!store)
    return result;
  for (QGraphicsItem *item : scene_->selectedItems())
    if (!item->parentItem() && item != pageItem_ &&
        store->idForItem(item).isValid())
      result.append(item);
  return result;
}

bool PdfViewer::selectionWasDragged() const {
  ItemStore *store = itemStore();
  for (auto it = moveStartPositions_.cbegin();
       store && it != moveStartPositions_.cend(); ++it) {
    QGraphicsItem *item = store->item(it.key());
    if (item && item->pos() != it.value())
      return true;
  }
  return false;
}

void PdfViewer::keepSelectionOnPage() {
  const QList<QGraphicsItem *> selected = selectedAnnotations();
  QRectF bounds;
  for (QGraphicsItem *item : selected)
    bounds |= item->sceneBoundingRect();
  if (!pageItem_ || bounds.isNull())
    return;
  const QRectF page = scene_->sceneRect();
  // Smaller than the page: entirely on it. Larger: covering it.
  auto shift = [](qreal low, qreal high, qreal pageLow, qreal pageHigh) {
    const qreal toLow = pageLow - low, toHigh = pageHigh - high;
    return qBound(qMin(toLow, toHigh), qreal(0), qMax(toLow, toHigh));
  };
  const QPointF back(
      shift(bounds.left(), bounds.right(), page.left(), page.right()),
      shift(bounds.top(), bounds.bottom(), page.top(), page.bottom()));
  if (!back.isNull())
    for (QGraphicsItem *item : selected)
      item->moveBy(back.x(), back.y());
}

void PdfViewer::updateTransformHandles() {
  if (!toolManager_ || (handles_ && handles_->isTransforming()))
    return;
  QList<QGraphicsItem *> targets;
  if (hasPdf() && mode_ == Mode::Annotate &&
      specialTool_ == SpecialTool::None &&
      toolManager_->activeToolType() == ToolManager::ToolType::Selection)
    targets = selectedAnnotations();
  const bool several = targets.size() > 1;
  const ItemId only =
      targets.size() == 1 ? itemStore()->idForItem(targets.first()) : ItemId();
  if (handles_ && (targets.isEmpty() || handles_->isForSelection() != several ||
                   (!several && !(handles_->targetItemId() == only))))
    removeTransformHandles();

  if (!handles_ && !targets.isEmpty()) {
    handles_ = new TransformHandleItem(only, itemStore(), this);
    scene_->addItem(handles_);
    connect(handles_, &TransformHandleItem::transformStarted, this,
            &PdfViewer::beginResize);
    connect(handles_, &TransformHandleItem::transformCompleted, this,
            &PdfViewer::finishResize);
    connect(handles_, &TransformHandleItem::resizeRestarted, this, [this]() {
      for (const ShapeState &state : std::as_const(resizeStart_))
        if (QGraphicsItem *item = itemStore()->item(state.id))
          state.applyTo(item);
    });
    // A single object is changed by its handles; a group of them is not.
    connect(handles_, &TransformHandleItem::resizeApplied, this,
            [this](qreal sx, qreal sy, const QPointF &anchor) {
              if (!handles_ || !handles_->isForSelection())
                return;
              for (QGraphicsItem *item : selectedAnnotations()) {
                if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
                  QFont font = text->font();
                  const qreal size =
                      font.pointSizeF() > 0 ? font.pointSizeF() : 14.0;
                  font.setPointSizeF(
                      qBound(8.0, size * (sx + sy) / 2.0, 256.0));
                  text->setFont(font);
                  const QPointF from = text->pos() - anchor;
                  text->setPos(anchor + QPointF(from.x() * sx, from.y() * sy));
                } else {
                  TransformHandleItem::scaleInScene(item, sx, sy, anchor);
                }
              }
            });
    connect(handles_, &TransformHandleItem::rotationApplied, this,
            [this](qreal angle, const QPointF &center) {
              if (!handles_ || !handles_->isForSelection())
                return;
              for (QGraphicsItem *item : selectedAnnotations()) {
                const QPointF local = item->mapFromScene(center);
                QTransform turn;
                turn.translate(local.x(), local.y());
                turn.rotate(angle);
                turn.translate(-local.x(), -local.y());
                item->setTransform(item->transform() * turn);
                item->setPos(item->pos() + center - item->mapToScene(local));
              }
            });
  }
  if (handles_)
    handles_->updateHandles();
}

void PdfViewer::removeTransformHandles() {
  if (!handles_)
    return;
  TransformHandleItem *gone = handles_;
  handles_ = nullptr;
  gone->clearTargetItem();
  if (gone->scene())
    gone->scene()->removeItem(gone);
  delete gone;
}

void PdfViewer::beginResize() {
  resizeStart_.clear();
  for (QGraphicsItem *item : selectedAnnotations())
    resizeStart_.append(ShapeState::of(itemStore()->idForItem(item), item));
}

void PdfViewer::finishResize() {
  keepSelectionOnPage();
  const QList<ShapeState> before = std::exchange(resizeStart_, {});
  QList<ShapeState> after;
  for (const ShapeState &state : before) {
    QGraphicsItem *item = itemStore()->item(state.id);
    after.append(item ? ShapeState::of(state.id, item) : state);
  }
  if (handles_)
    handles_->updateHandles();
  if (before == after)
    return;
  QPointer<ItemStore> guard = itemStore();
  auto apply = [guard](const QList<ShapeState> &states) {
    for (const ShapeState &state : states)
      if (QGraphicsItem *item = guard ? guard->item(state.id) : nullptr)
        state.applyTo(item);
  };
  addAction(std::make_unique<CallbackAction>(
      tr("Resize"), [apply, before]() { apply(before); },
      [apply, after]() { apply(after); }));
}

bool PdfViewer::nudgeSelection(const QKeyEvent *event) {
  if (!hasPdf() || mode_ == Mode::View || leftButtonDown_ ||
      (event->modifiers() &
       (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
    return false;
  const auto type = toolManager_->activeToolType();
  if (type != ToolManager::ToolType::Selection &&
      type != ToolManager::ToolType::LassoSelection)
    return false;
  // Arrows pressed in the search box bubble up here: not ours.
  if (searchBar_->isAncestorOf(QApplication::focusWidget()))
    return false;
  const qreal step = (event->modifiers() & Qt::ShiftModifier) ? 5.0 : 1.0;
  QPointF delta;
  switch (event->key()) {
  case Qt::Key_Left:
    delta.rx() = -step;
    break;
  case Qt::Key_Right:
    delta.rx() = step;
    break;
  case Qt::Key_Up:
    delta.ry() = -step;
    break;
  case Qt::Key_Down:
    delta.ry() = step;
    break;
  default:
    return false;
  }
  // Arrows mean screen directions, also on a rotated page.
  delta = QTransform().rotate(-pageRotation_).map(delta);
  ItemStore *store = itemStore();
  QList<QPair<ItemId, QGraphicsItem *>> targets;
  for (QGraphicsItem *item : scene_->selectedItems()) {
    const ItemId id = store->idForItem(item);
    if (id.isValid() && (item->flags() & QGraphicsItem::ItemIsMovable))
      targets.append({id, item});
  }
  if (targets.isEmpty())
    return false;

  // Key repeat extends the previous step as long as nothing else has touched
  // the same objects.
  bool extend = event->isAutoRepeat() && nudge_ &&
                nudge_->positions.size() == targets.size();
  for (int i = 0; extend && i < targets.size(); ++i)
    extend = nudge_->positions.contains(targets[i].first) &&
             nudge_->positions.value(targets[i].first).second ==
                 targets[i].second->pos();
  if (!extend) {
    nudge_ = std::make_shared<Nudge>();
    for (const auto &t : targets)
      nudge_->positions.insert(t.first, {t.second->pos(), t.second->pos()});
  }
  for (const auto &t : targets)
    t.second->moveBy(delta.x(), delta.y());
  keepSelectionOnPage();
  for (const auto &t : targets)
    nudge_->positions[t.first].second = t.second->pos();
  updateTransformHandles();
  if (extend) {
    emit documentModified();
    return true;
  }
  QPointer<ItemStore> guard = store;
  const std::shared_ptr<Nudge> state = nudge_;
  auto apply = [guard, state](bool after) {
    for (auto it = state->positions.cbegin(); it != state->positions.cend();
         ++it)
      if (QGraphicsItem *item = guard ? guard->item(it.key()) : nullptr)
        item->setPos(after ? it.value().second : it.value().first);
  };
  addAction(std::make_unique<CallbackAction>(
      tr("Move"), [apply]() { apply(false); }, [apply]() { apply(true); }));
  return true;
}

void PdfViewer::mousePressEvent(QMouseEvent *event) {
  if (!hasPdf()) {
    QGraphicsView::mousePressEvent(event);
    return;
  }
  if (viewPanButton_ != Qt::NoButton)
    return; // nothing else starts while the view is being dragged
  if (event->button() == Qt::MiddleButton ||
      (event->button() == Qt::LeftButton && spaceHeld_)) {
    if (!hasDragInProgress()) {
      viewPanButton_ = event->button();
      lastPanPoint_ = event->pos();
      viewport()->setCursor(Qt::ClosedHandCursor);
    }
    event->accept();
    return;
  }
  // Another button pressed during a left drag starts nothing.
  if (leftButtonDown_ && event->button() != Qt::LeftButton &&
      (event->buttons() & Qt::LeftButton))
    return;

  // Clicks inside an open text/diagram editor place the caret or select
  // text; the tools would otherwise swallow them.
  editorGesture_ = mode_ != Mode::View && openEditorAt(event->pos());
  if (editorGesture_) {
    QGraphicsView::mousePressEvent(event);
    return;
  }

  QPointF sp = mapToScene(event->pos());
  emit cursorPositionChanged(sp);

  const bool left = event->button() == Qt::LeftButton;
  if (left) {
    leftButtonDown_ = true;
    ignoreUntilRelease_ = false;
    dragStartScene_ = sp;
  }

  // Handle screenshot selection mode (PDF-specific tool; works in both modes)
  if (specialTool_ == SpecialTool::ScreenshotSelection) {
    // Only the left button starts a capture; right-click opens the context
    // menu and must not drop a stray rubber band on the page.
    if (!left) {
      return;
    }
    // A previous band can survive a lost release – never leak it.
    removeScreenshotBand();
    startPoint_ = sp;
    screenshotSelectionRect_ =
        new QGraphicsRectItem(QRectF(startPoint_, startPoint_));
    QPen selectionPen(Qt::blue, 2, Qt::DashLine);
    screenshotSelectionRect_->setPen(selectionPen);
    screenshotSelectionRect_->setBrush(QBrush(QColor(100, 149, 237, 50)));
    screenshotSelectionRect_->setZValue(1000);
    scene_->addItem(screenshotSelectionRect_);
    return;
  }

  // In View mode, only allow panning (handled by ScrollHandDrag)
  if (mode_ == Mode::View) {
    QGraphicsView::mousePressEvent(event);
    return;
  }

  // A click elsewhere closes an editor opened by double-click; drawing tools
  // never pass the click to the scene, so it would stay open.
  if (left)
    finishInlineEditors();

  // Check if current tool uses rubber band selection (let QGraphicsView handle
  // it)
  Tool *tool = toolManager_->activeTool();
  if (tool && tool->usesRubberBandSelection()) {
    moveStartPositions_.clear();
    if (!left)
      return; // right-click: see contextMenuEvent

    // Shift adds to / removes from the selection. Qt only knows Ctrl for
    // this, so toggle items here and pass Shift+rubber-band on as Ctrl.
    // A resize handle takes the press as it is: no snapping to whatever
    // annotation happens to be close by.
    if (handles_ && items(event->pos()).value(0) == handles_) {
      selectOffset_ = QPoint();
      QGraphicsView::mousePressEvent(event);
      return;
    }
    const QPoint pos = snapToAnnotation(event->pos());
    selectOffset_ = pos - event->pos();
    Qt::KeyboardModifiers modifiers = event->modifiers();
    if (modifiers & Qt::ShiftModifier) {
      if (QGraphicsItem *hit = annotationAt(pos)) {
        hit->setSelected(!hit->isSelected());
        ignoreUntilRelease_ = true;
        return;
      }
      modifiers |= Qt::ControlModifier;
    }
    QMouseEvent press(event->type(), event->position() + selectOffset_,
                      event->globalPosition() + selectOffset_, event->button(),
                      event->buttons(), modifiers);
    QGraphicsView::mousePressEvent(&press);
    // Remember where the (possibly just selected) items start, so a drag
    // becomes one undoable move on release.
    if (ItemStore *store = itemStore()) {
      for (QGraphicsItem *item : scene_->selectedItems()) {
        if (!item || item->parentItem() || item == pageItem_)
          continue;
        const ItemId id = store->idForItem(item);
        if (id.isValid())
          moveStartPositions_.insert(id, item->pos());
      }
    }
    return;
  }

  // Delegate to the current tool
  if (tool) {
    const ToolManager::ToolType type = toolManager_->activeToolType();
    const bool placedByClick = type == ToolManager::ToolType::Text ||
                               type == ToolManager::ToolType::Fill ||
                               type == ToolManager::ToolType::Mermaid;
    // The desk around the page is not part of the document.
    if (left && placedByClick && !scene_->sceneRect().contains(sp)) {
      ignoreUntilRelease_ = true;
      return;
    }
    tool->mousePressEvent(event, onPage(sp));
  }
}

void PdfViewer::mouseMoveEvent(QMouseEvent *event) {
  if (!hasPdf()) {
    QGraphicsView::mouseMoveEvent(event);
    return;
  }
  if (viewPanButton_ != Qt::NoButton) {
    if (!(event->buttons() & viewPanButton_)) { // release got lost
      viewPanButton_ = Qt::NoButton;
      restoreViewportCursor();
    } else {
      const QPoint delta = event->pos() - lastPanPoint_;
      lastPanPoint_ = event->pos();
      horizontalScrollBar()->setValue(horizontalScrollBar()->value() -
                                      delta.x());
      verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
    }
    return;
  }
  if (editorGesture_) {
    QGraphicsView::mouseMoveEvent(event);
    return;
  }

  QPointF cp = mapToScene(event->pos());
  emit cursorPositionChanged(cp);

  if (ignoreUntilRelease_ && (event->buttons() & Qt::LeftButton))
    return; // rest of a cancelled drag

  // Handle screenshot selection mode
  if (specialTool_ == SpecialTool::ScreenshotSelection) {
    if (screenshotSelectionRect_ && (event->buttons() & Qt::LeftButton)) {
      screenshotSelectionRect_->setRect(QRectF(startPoint_, cp).normalized());
    }
    return;
  }

  // In View mode, only allow panning
  if (mode_ == Mode::View) {
    QGraphicsView::mouseMoveEvent(event);
    return;
  }

  // Check if current tool uses rubber band selection
  Tool *tool = toolManager_->activeTool();
  if (tool && tool->usesRubberBandSelection()) {
    // Carry the press's near-miss correction through the drag, or a moved
    // item would lag behind by it.
    const QPointF offset =
        (event->buttons() & Qt::LeftButton) ? selectOffset_ : QPoint();
    QMouseEvent move(event->type(), event->position() + offset,
                     event->globalPosition() + offset, event->button(),
                     event->buttons(), event->modifiers());
    QGraphicsView::mouseMoveEvent(&move);
    if ((event->buttons() & Qt::LeftButton) && selectionWasDragged())
      keepSelectionOnPage();
    if (event->buttons() & Qt::LeftButton)
      updateTransformHandles(); // the box around several follows them
    return;
  }

  // Delegate to the current tool
  if (tool) {
    tool->mouseMoveEvent(event,
                         onPage(constrainedPoint(cp, event->modifiers())));
  }
}

void PdfViewer::mouseReleaseEvent(QMouseEvent *event) {
  if (!hasPdf()) {
    QGraphicsView::mouseReleaseEvent(event);
    return;
  }
  if (viewPanButton_ != Qt::NoButton) {
    if (event->button() == viewPanButton_) {
      viewPanButton_ = Qt::NoButton;
      restoreViewportCursor();
      if (spaceHeld_)
        viewport()->setCursor(Qt::OpenHandCursor);
    }
    return;
  }
  if (editorGesture_) {
    editorGesture_ = false;
    leftButtonDown_ = false;
    QGraphicsView::mouseReleaseEvent(event);
    return;
  }

  const QPointF ep =
      onPage(constrainedPoint(mapToScene(event->pos()), event->modifiers()));
  if (event->button() == Qt::LeftButton) {
    leftButtonDown_ = false;
    if (ignoreUntilRelease_) {
      ignoreUntilRelease_ = false;
      return;
    }
  }

  // Handle screenshot selection mode
  if (specialTool_ == SpecialTool::ScreenshotSelection) {
    // Only the button that started the capture ends it.
    if (event->button() != Qt::LeftButton || !screenshotSelectionRect_) {
      return;
    }
    const QRectF selectionRect = screenshotSelectionRect_->rect();
    removeScreenshotBand();

    if (selectionRect.width() > 5 && selectionRect.height() > 5) {
      captureScreenshot(selectionRect);
      // One capture per activation; otherwise every later drag would keep
      // pasting screenshots into the canvas.
      setScreenshotSelectionMode(false);
    }
    return;
  }

  // In View mode, only allow panning
  if (mode_ == Mode::View) {
    QGraphicsView::mouseReleaseEvent(event);
    return;
  }

  // Check if current tool uses rubber band selection
  Tool *tool = toolManager_->activeTool();
  if (tool && tool->usesRubberBandSelection()) {
    QMouseEvent release(event->type(), event->position() + selectOffset_,
                        event->globalPosition() + selectOffset_,
                        event->button(), event->buttons(), event->modifiers());
    QGraphicsView::mouseReleaseEvent(&release);
    if (event->button() == Qt::LeftButton && !moveStartPositions_.isEmpty()) {
      if (selectionWasDragged())
        keepSelectionOnPage();
      ItemStore *store = itemStore();
      auto composite = std::make_unique<CompositeAction>();
      for (auto it = moveStartPositions_.cbegin();
           it != moveStartPositions_.cend(); ++it) {
        QGraphicsItem *item = store ? store->item(it.key()) : nullptr;
        if (item && item->pos() != it.value()) {
          composite->addAction(std::make_unique<MoveAction>(
              it.key(), store, it.value(), item->pos()));
        }
      }
      moveStartPositions_.clear();
      if (!composite->isEmpty())
        addAction(std::move(composite));
      updateTransformHandles();
    }
    return;
  }

  // Delegate to the current tool
  if (tool) {
    tool->mouseReleaseEvent(event, ep);
  }
}

void PdfViewer::mouseDoubleClickEvent(QMouseEvent *event) {
  if (!hasPdf()) {
    QGraphicsView::mouseDoubleClickEvent(event);
    return;
  }

  if (mode_ == Mode::View || specialTool_ != SpecialTool::None) {
    QGraphicsView::mouseDoubleClickEvent(event);
    return;
  }

  // Inside an open editor a double-click selects a word; with a selection
  // tool it opens a text / diagram / text-on-path annotation for editing.
  Tool *tool = toolManager_->activeTool();
  if (openEditorAt(event->pos()) || (tool && tool->usesRubberBandSelection())) {
    QGraphicsView::mouseDoubleClickEvent(event);
    return;
  }
  // Forward to the active tool so it can implement double-click gestures
  // (e.g. finalizing a Bezier / text-on-path).
  if (tool && !tool->usesDoubleClick()) {
    // A fast second click arrives as a double-click; handle it as a new
    // press or quick successive strokes/shapes would be dropped.
    mousePressEvent(event);
    return;
  }
  if (tool) {
    tool->mouseDoubleClickEvent(event, mapToScene(event->pos()));
  }
}

void PdfViewer::keyPressEvent(QKeyEvent *event) {
  if (!event) {
    return;
  }
  // Enter commits and Escape discards an in-progress path gesture; when no
  // gesture is running the keys keep their window-level meaning.
  Tool *tool = toolManager_ ? toolManager_->activeTool() : nullptr;
  if (tool && tool->hasActiveGesture()) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      tool->finishGesture();
      event->accept();
      return;
    }
    if (event->key() == Qt::Key_Escape) {
      tool->cancelGesture();
      event->accept();
      return;
    }
  }
  // An inline text editor gets every key (it needs Home/End, Space, Esc).
  if (isTyping()) {
    QGraphicsView::keyPressEvent(event);
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    // One step at a time: special mode, drag, search, selection.
    if (specialTool_ != SpecialTool::None) {
      setScreenshotSelectionMode(false);
    } else if (cancelDrag()) {
    } else if (searchBar_->isVisible()) {
      closeSearch();
    } else if (!scene_->selectedItems().isEmpty()) {
      scene_->clearSelection();
    } else {
      QGraphicsView::keyPressEvent(event);
      return;
    }
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_F3 && hasPdf()) {
    if (!searchBar_->isVisible())
      openSearch();
    else if (event->modifiers() & Qt::ShiftModifier)
      findPrevious();
    else
      findNext();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier) {
    if (!event->isAutoRepeat()) {
      spaceHeld_ = true;
      if (!leftButtonDown_)
        viewport()->setCursor(Qt::OpenHandCursor);
    }
    event->accept();
    return;
  }
  if (nudgeSelection(event)) {
    event->accept();
    return;
  }
  // Page navigation. QGraphicsView would consume these keys for scrolling,
  // so the window-level shortcuts never saw them once the viewer had focus.
  if (event->modifiers() == Qt::NoModifier) {
    switch (event->key()) {
    case Qt::Key_PageDown:
      nextPage();
      event->accept();
      return;
    case Qt::Key_PageUp:
      previousPage();
      event->accept();
      return;
    case Qt::Key_Home:
      firstPage();
      event->accept();
      return;
    case Qt::Key_End:
      lastPage();
      event->accept();
      return;
    default:
      break;
    }
  }
  QGraphicsView::keyPressEvent(event);
}

void PdfViewer::keyReleaseEvent(QKeyEvent *event) {
  if (event && event->key() == Qt::Key_Space && !event->isAutoRepeat() &&
      spaceHeld_) {
    spaceHeld_ = false;
    if (viewPanButton_ == Qt::NoButton)
      restoreViewportCursor();
    event->accept();
    return;
  }
  QGraphicsView::keyReleaseEvent(event);
}

void PdfViewer::focusOutEvent(QFocusEvent *event) {
  if (spaceHeld_) { // its release will go elsewhere
    spaceHeld_ = false;
    restoreViewportCursor();
  }
  QGraphicsView::focusOutEvent(event);
}

void PdfViewer::contextMenuEvent(QContextMenuEvent *event) {
  if (!hasPdf() || isTyping() || openEditorAt(event->pos())) {
    QGraphicsView::contextMenuEvent(event);
    return;
  }
  if (leftButtonDown_)
    return;

  // With a selection tool the menu acts on what was right-clicked.
  Tool *tool = toolManager_->activeTool();
  if (event->reason() == QContextMenuEvent::Mouse && mode_ != Mode::View &&
      tool &&
      (tool->usesRubberBandSelection() ||
       toolManager_->activeToolType() ==
           ToolManager::ToolType::LassoSelection)) {
    QGraphicsItem *hit = annotationAt(snapToAnnotation(event->pos()));
    if (!hit || !hit->isSelected()) {
      scene_->clearSelection();
      if (hit)
        hit->setSelected(true);
    }
  }

  QMenu menu(this);
  menu.addAction(tr("Delete"), this, &PdfViewer::deleteSelectedItems)
      ->setEnabled(!scene_->selectedItems().isEmpty());
  menu.addAction(tr("Select All Annotations"), this, &PdfViewer::selectAll);
  menu.addSeparator();
  menu.addAction(tr("Previous Page"), this, &PdfViewer::previousPage)
      ->setEnabled(currentPage_ > 0);
  menu.addAction(tr("Next Page"), this, &PdfViewer::nextPage)
      ->setEnabled(currentPage_ < pageCount() - 1);
  menu.addAction(tr("Fit Width"), this, &PdfViewer::fitToWidth);
  menu.addAction(tr("Fit Page"), this, &PdfViewer::fitToPage);
  menu.exec(event->globalPos());
}

void PdfViewer::wheelEvent(QWheelEvent *event) {
  if (event->modifiers() & Qt::ControlModifier) {
    // Trackpads send many small deltas: one zoom step per notch (120),
    // like the canvas, instead of one per event (and none for sideways
    // scrolling).
    wheelZoomAccum_ += event->angleDelta().y();
    while (wheelZoomAccum_ >= 120) {
      wheelZoomAccum_ -= 120;
      zoomIn();
    }
    while (wheelZoomAccum_ <= -120) {
      wheelZoomAccum_ += 120;
      zoomOut();
    }
    event->accept();
    return;
  }

  // Scrolling on past the edge of a page turns it, as in other viewers.
  const QPoint delta = event->angleDelta();
  const QScrollBar *bar = verticalScrollBar();
  const bool atEdge = delta.y() < 0 ? bar->value() >= bar->maximum()
                                    : bar->value() <= bar->minimum();
  const bool turns =
      hasPdf() && atEdge && delta.y() != 0 &&
      std::abs(delta.y()) > std::abs(delta.x()) &&
      event->modifiers() == Qt::NoModifier &&
      event->buttons() == Qt::NoButton &&
      event->phase() != Qt::ScrollMomentum &&
      (delta.y() < 0 ? currentPage_ < pageCount() - 1 : currentPage_ > 0);
  if (!turns) {
    wheelPageAccum_ = 0;
    QGraphicsView::wheelEvent(event);
    return;
  }
  if ((wheelPageAccum_ < 0) != (delta.y() < 0))
    wheelPageAccum_ = 0;
  wheelPageAccum_ += delta.y();
  if (wheelPageAccum_ <= -120) {
    wheelPageAccum_ = 0;
    nextPage();
  } else if (wheelPageAccum_ >= 120) {
    wheelPageAccum_ = 0;
    previousPage();
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
  }
  event->accept();
}

// Helper function to check if a URL points to a PDF file
static bool isPdfFile(const QUrl &url) {
  if (url.isLocalFile()) {
    QString extension = QFileInfo(url.toLocalFile()).suffix().toLower();
    return extension == "pdf";
  }
  return false;
}

// Helper function to check if mime data contains a PDF file
static bool containsPdfFile(const QMimeData *mimeData) {
  if (mimeData->hasUrls()) {
    for (const QUrl &url : mimeData->urls()) {
      if (isPdfFile(url)) {
        return true;
      }
    }
  }
  return false;
}

void PdfViewer::dragEnterEvent(QDragEnterEvent *event) {
  // Accept the drag if it contains PDF files
  if (containsPdfFile(event->mimeData())) {
    dragAccepted_ = true;
    event->acceptProposedAction();
    return;
  }
  dragAccepted_ = false;
  // Let the base class handle other drag events
  QGraphicsView::dragEnterEvent(event);
}

void PdfViewer::dragMoveEvent(QDragMoveEvent *event) {
  // Accept the drag move if it contains PDF files
  if (dragAccepted_ && containsPdfFile(event->mimeData())) {
    event->acceptProposedAction();
    return;
  }
  QGraphicsView::dragMoveEvent(event);
}

void PdfViewer::dragLeaveEvent(QDragLeaveEvent *event) {
  if (dragAccepted_) {
    dragAccepted_ = false;
    event->accept();
    return;
  }
  QGraphicsView::dragLeaveEvent(event);
}

void PdfViewer::dropEvent(QDropEvent *event) {
  // Handle the dropped PDF files
  const QMimeData *mimeData = event->mimeData();

  if (mimeData->hasUrls()) {
    dragAccepted_ = false;
    for (const QUrl &url : mimeData->urls()) {
      if (isPdfFile(url)) {
        emit pdfFileDropped(url.toLocalFile());
        event->acceptProposedAction();
        return;
      }
    }
  }

  QGraphicsView::dropEvent(event);
}

void PdfViewer::captureScreenshot(const QRectF &rect) {
  if (!hasPdf() || rect.isEmpty()) {
    return;
  }

  // Only the page (with its annotations) belongs in the picture: not the
  // grey surroundings, selection outlines or tool previews.
  const QRectF area =
      pageItem_ ? rect.intersected(pageItem_->sceneBoundingRect()) : rect;
  if (area.isEmpty()) {
    return;
  }
  scene_->clearSelection();
  QList<QGraphicsItem *> helpers;
  for (QGraphicsItem *item : scene_->items()) {
    if (!item->parentItem() && item != pageItem_ && item->isVisible() &&
        !itemStore()->idForItem(item).isValid()) {
      item->hide();
      helpers.append(item);
    }
  }

  // Scale the screenshot to match the effective render DPI of the page.
  // The page pixmap is rendered at effectiveRenderDpi() and displayed in the
  // scene with a scale factor of (renderDpi_ / effectiveRenderDpi()). If we
  // create the screenshot at just the scene-coordinate size (base DPI), we
  // lose the extra resolution when the view is zoomed in or resized with
  // fit-to modes.  By scaling up the target image, scene_->render()
  // composites the high-res pixmap closer to its native resolution,
  // preserving quality.
  const int effectiveDpi = effectiveRenderDpi();
  const double dpiScale =
      static_cast<double>(effectiveDpi) / static_cast<double>(renderDpi_);
  // Also honour the device-pixel ratio so HiDPI screens don't lose detail.
  // We use qMax rather than multiplying because the underlying page pixmap
  // only contains dpiScale worth of resolution; exceeding that would just
  // produce interpolated (upscaled) pixels without adding real detail.
  const double dpr = qMax(1.0, static_cast<double>(devicePixelRatioF()));
  const double scaleFactor = qMax(dpiScale, dpr);

  QSize imageSize(
      qMax(1, static_cast<int>(std::ceil(area.width() * scaleFactor))),
      qMax(1, static_cast<int>(std::ceil(area.height() * scaleFactor))));

  // Create an image to render the selected area
  QImage screenshot(imageSize, QImage::Format_ARGB32);
  // Fill with white background (standard PDF background color)
  // instead of transparent to ensure proper visibility
  screenshot.fill(Qt::white);

  QPainter painter(&screenshot);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);

  // Render the scene area (including PDF page and any annotations)
  // The target rect covers the full (scaled) image so that the scene content
  // in `rect` is painted at the higher resolution.
  scene_->render(&painter, screenshot.rect(), area);

  painter.end();
  for (QGraphicsItem *item : helpers)
    item->show();
  // Turned the way the page was being viewed.
  if (pageRotation_ != 0)
    screenshot = screenshot.transformed(QTransform().rotate(pageRotation_));

  // Emit the signal with the captured image
  emit screenshotCaptured(screenshot);
}

// --- Search Implementation ---

void PdfViewer::openSearch() {
  if (!hasPdf()) {
    return;
  }
  searchBar_->activate();
}

void PdfViewer::closeSearch() {
  searchTimer_->stop();
  {
    // deactivate() emits closed(), which is connected back to this slot.
    const QSignalBlocker blocker(searchBar_);
    searchBar_->deactivate();
  }
  searchModel_->setSearchString(QString());
  currentMatchIndex_ = -1;
  totalMatchCount_ = 0;
  currentPageHighlights_.clear();
  highlightedMatchPage_ = -1;
  highlightedMatchIndexOnPage_ = -1;
  viewport()->update();
  scene_->invalidate(scene_->sceneRect(), QGraphicsScene::ForegroundLayer);
}

void PdfViewer::performSearch(const QString &text) {
  if (text.isEmpty()) {
    searchTimer_->stop();
    searchModel_->setSearchString(QString());
    currentMatchIndex_ = -1;
    totalMatchCount_ = 0;
    currentPageHighlights_.clear();
    highlightedMatchPage_ = -1;
    highlightedMatchIndexOnPage_ = -1;
    searchBar_->setMatchInfo(0, 0);
    viewport()->update();
    scene_->invalidate(scene_->sceneRect(), QGraphicsScene::ForegroundLayer);
    return;
  }

  // Results arrive asynchronously via onSearchResultsChanged().
  searchStartPage_ = currentPage_;
  searchUserNavigated_ = false;
  currentMatchIndex_ = -1;
  totalMatchCount_ = 0;
  currentPageHighlights_.clear();
  highlightedMatchPage_ = -1;
  highlightedMatchIndexOnPage_ = -1;
  searchNextPage_ = 0;
  searchTimer_->start();
  searchModel_->setSearchString(text);
  onSearchResultsChanged();
}

void PdfViewer::searchSomePages() {
  QElapsedTimer budget;
  budget.start();
  const int pages = pageCount();
  // Asking for a page's results makes the model search it now.
  while (searchNextPage_ < pages && budget.elapsed() < 15)
    searchModel_->resultsOnPage(searchNextPage_++);
  if (searchNextPage_ >= pages) {
    searchTimer_->stop();
    onSearchResultsChanged();
  }
}

void PdfViewer::onSearchResultsChanged() {
  if (!searchModel_ || searchModel_->searchString().isEmpty())
    return;
  totalMatchCount_ = searchModel_->rowCount(QModelIndex());
  if (totalMatchCount_ <= 0) {
    currentMatchIndex_ = -1;
    currentPageHighlights_.clear();
    highlightedMatchPage_ = -1;
    highlightedMatchIndexOnPage_ = -1;
    searchBar_->setMatchInfo(0, 0, searchTimer_->isActive());
    viewport()->update();
    scene_->invalidate(scene_->sceneRect(), QGraphicsScene::ForegroundLayer);
    return;
  }
  if (!searchUserNavigated_) {
    // Results arrive in batches: until the user steps through matches, keep
    // targeting the first match on or after the page the search started on
    // (an early batch may only contain earlier pages).
    int preferred = 0;
    for (int i = 0; i < totalMatchCount_; ++i) {
      if (searchModel_->resultAtIndex(i).page() >= searchStartPage_) {
        preferred = i;
        break;
      }
    }
    if (preferred != currentMatchIndex_) {
      currentMatchIndex_ = preferred;
      navigateToMatch(currentMatchIndex_);
      return;
    }
  }
  // More results for the current target: refresh count and highlights.
  searchBar_->setMatchInfo(currentMatchIndex_ + 1, totalMatchCount_);
  updateSearchHighlights();
  viewport()->update();
  scene_->invalidate(scene_->sceneRect(), QGraphicsScene::ForegroundLayer);
}

void PdfViewer::findNext() {
  if (totalMatchCount_ <= 0) {
    return;
  }
  searchUserNavigated_ = true;
  currentMatchIndex_ = (currentMatchIndex_ + 1) % totalMatchCount_;
  navigateToMatch(currentMatchIndex_);
}

void PdfViewer::findPrevious() {
  if (totalMatchCount_ <= 0) {
    return;
  }
  searchUserNavigated_ = true;
  currentMatchIndex_ =
      (currentMatchIndex_ - 1 + totalMatchCount_) % totalMatchCount_;
  navigateToMatch(currentMatchIndex_);
}

void PdfViewer::navigateToMatch(int index) {
  if (index < 0 || index >= totalMatchCount_) {
    return;
  }

  QPdfLink link = searchModel_->resultAtIndex(index);
  int matchPage = link.page();

  // Navigate to the page if different
  const bool turnedPage = matchPage != currentPage_;
  if (turnedPage) {
    // goToPage will call updateSearchHighlights
    goToPage(matchPage);
  } else {
    updateSearchHighlights();
  }

  // Track which match is the "active" one for distinct highlighting
  highlightedMatchPage_ = matchPage;
  // Determine the index-on-page for this match
  QList<QPdfLink> pageResults = searchModel_->resultsOnPage(matchPage);
  highlightedMatchIndexOnPage_ = -1;
  for (int i = 0; i < pageResults.size(); ++i) {
    if (pageResults[i].rectangles() == link.rectangles()) {
      highlightedMatchIndexOnPage_ = i;
      break;
    }
  }

  searchBar_->setMatchInfo(index + 1, totalMatchCount_);

  // Scroll to make the match visible
  QList<QRectF> rects = link.rectangles();
  if (!rects.isEmpty()) {
    QRectF mapped = textRectInScene(matchPage, rects.first());
    // Add generous padding so the match isn't right at the edge
    mapped.adjust(-30, -30, 30, 30);
    // Clear of the search bar, which floats over the top of the view.
    const int yMargin =
        searchBar_->isVisible() ? searchBar_->height() + 16 : 50;
    ensureVisible(mapped, 50, yMargin);
    if (turnedPage) // again once the new page's scroll bars have settled
      QTimer::singleShot(0, this, [this, mapped, yMargin, matchPage]() {
        if (currentPage_ == matchPage)
          ensureVisible(mapped, 50, yMargin);
      });
  }

  viewport()->update();
  scene_->invalidate(scene_->sceneRect(), QGraphicsScene::ForegroundLayer);
}

int PdfViewer::textRotation(int pageIndex) {
  // From Qt 6.7 text is reported where it lies on the page as rendered. Before
  // that it came in the page's unturned coordinates (measured from the turned
  // page's height), and Qt does not say how a page is turned. The rendered
  // page does: the text lies where the ink is.
  if (QLibraryInfo::version() >= QVersionNumber(6, 7))
    return 0;
  const auto known = textRotation_.constFind(pageIndex);
  if (known != textRotation_.cend())
    return *known;
  int best = 0;
  const QSizeF size = document_->pageSize(pageIndex);
  const QList<QPolygonF> lines =
      document_->document()->getAllText(pageIndex).bounds();
  const QImage image = document_->renderPage(pageIndex, 72, false);
  if (!lines.isEmpty() && !image.isNull() && !size.isEmpty()) {
    // Edges of what is drawn: finds text on paper of any colour.
    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    QList<QPoint> edges;
    for (int y = 0; y < gray.height(); ++y) {
      const uchar *line = gray.constScanLine(y);
      for (int x = 1; x < gray.width(); ++x)
        if (qAbs(line[x] - line[x - 1]) > 48)
          edges.append({x, y});
    }
    // How many of them the text rectangles account for, turned by @p angle.
    auto covered = [&](int angle) {
      QImage mask(gray.size(), QImage::Format_Grayscale8);
      mask.fill(Qt::black);
      QPainter painter(&mask);
      painter.scale(gray.width() / size.width(), gray.height() / size.height());
      for (const QPolygonF &line : lines)
        painter.fillRect(turnedTextRect(line.boundingRect(), size, angle)
                             .adjusted(-1, -1, 1, 1),
                         Qt::white);
      painter.end();
      return std::count_if(edges.cbegin(), edges.cend(), [&](const QPoint &p) {
        return mask.constScanLine(p.y())[p.x()] != 0;
      });
    };
    const auto upright = covered(0);
    auto most = upright;
    for (int angle : {90, 180, 270}) {
      const auto count = covered(angle);
      // Only a clear win over "not turned", which is the usual case.
      if (count > most && count > upright + edges.size() / 20) {
        most = count;
        best = angle;
      }
    }
  }
  textRotation_.insert(pageIndex, best);
  return best;
}

QRectF PdfViewer::textRectInScene(int pageIndex, const QRectF &rect) {
  const QSizeF size = document_->pageSize(pageIndex);
  if (size.isEmpty())
    return QRectF();
  // (Qt reports some turned text with a negative width or height.)
  const QRectF turned =
      turnedTextRect(rect.normalized(), size, textRotation(pageIndex));
  const double sx = scene_->sceneRect().width() / size.width();
  const double sy = scene_->sceneRect().height() / size.height();
  return QRectF(turned.x() * sx, turned.y() * sy, turned.width() * sx,
                turned.height() * sy);
}

void PdfViewer::updateSearchHighlights() {
  currentPageHighlights_.clear();
  if (!hasPdf() || !searchModel_ || searchModel_->searchString().isEmpty()) {
    return;
  }

  const QList<QPdfLink> pageResults = searchModel_->resultsOnPage(currentPage_);
  for (const QPdfLink &link : pageResults) {
    for (const QRectF &r : link.rectangles()) {
      currentPageHighlights_.append(textRectInScene(currentPage_, r));
    }
  }
}

void PdfViewer::drawForeground(QPainter *painter, const QRectF &rect) {
  Q_UNUSED(rect);
  if (currentPageHighlights_.isEmpty()) {
    return;
  }

  painter->save();

  // Determine active match rectangles for distinct highlighting
  QList<QRectF> activeRects;
  if (highlightedMatchPage_ == currentPage_ &&
      highlightedMatchIndexOnPage_ >= 0) {
    QList<QPdfLink> pageResults = searchModel_->resultsOnPage(currentPage_);
    if (highlightedMatchIndexOnPage_ < pageResults.size()) {
      QPdfLink activeLink = pageResults[highlightedMatchIndexOnPage_];
      for (const QRectF &r : activeLink.rectangles())
        activeRects.append(textRectInScene(currentPage_, r));
    }
  }

  // Draw all highlights (yellow, semi-transparent)
  for (const QRectF &r : currentPageHighlights_) {
    bool isActive = false;
    for (const QRectF &ar : activeRects) {
      if (qAbs(ar.x() - r.x()) < 1 && qAbs(ar.y() - r.y()) < 1) {
        isActive = true;
        break;
      }
    }

    if (isActive) {
      // Active match: orange highlight with border
      painter->setPen(QPen(QColor(245, 130, 30), 2));
      painter->setBrush(QColor(245, 160, 50, 100));
    } else {
      // Other matches: yellow highlight
      painter->setPen(Qt::NoPen);
      painter->setBrush(QColor(255, 230, 0, 80));
    }
    painter->drawRoundedRect(r, 2, 2);
  }

  painter->restore();
}

void PdfViewer::resizeEvent(QResizeEvent *event) {
  // What was in view, found with the old size.
  const bool atTop =
      verticalScrollBar()->value() <= verticalScrollBar()->minimum();
  const QPointF middle = mapToScene(
      QPoint(event->oldSize().width() / 2, event->oldSize().height() / 2));
  QGraphicsView::resizeEvent(event);
  if (fit_ != Fit::None && hasPdf()) {
    applyFit();
    if (atTop)
      verticalScrollBar()->setValue(verticalScrollBar()->minimum());
    else
      centerOn(middle);
  }
  // Reposition the search bar when the viewer is resized
  // (activate() would also steal focus and re-select the typed text).
  if (searchBar_ && searchBar_->isVisible()) {
    searchBar_->positionInParent();
  }
}

void PdfViewer::scrollContentsBy(int dx, int dy) {
  QGraphicsView::scrollContentsBy(dx, dy);
  // Scrolling the viewport also moves its child widgets; keep the search
  // bar pinned to the top-right corner instead of scrolling it away.
  if (searchBar_ && searchBar_->isVisible()) {
    searchBar_->positionInParent();
  }
}

#endif // HAVE_QT_PDF
