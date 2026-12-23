/**
 * @file pdf_viewer.h
 * @brief PDF viewing widget with annotation support.
 *
 * This file defines the PdfViewer class, a QGraphicsView-based widget
 * that displays PDF pages with editable overlay annotations.
 */
#ifndef PDF_VIEWER_H
#define PDF_VIEWER_H

#ifdef HAVE_QT_PDF

#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHash>
#include <QMimeData>
#include <QWidget>
#include <memory>

#include "../core/action.h"
#include "../core/pdf_document.h"
#include "../core/pdf_overlay.h"
#include "../core/scene_controller.h"
#include "../core/scene_renderer.h"
#include "../core/undo_redo_manager.h"
#include "../tools/tool_manager.h"
#include <QPdfSearchModel>
#include <functional>

class SearchBar;
class QTimer;
class TransformHandleItem;

/**
 * @brief Graphics item for displaying a PDF page as background.
 *
 * This item renders a PDF page and is set as non-selectable and
 * non-movable to act as a read-only background layer.
 */
class PdfPageItem : public QGraphicsPixmapItem {
public:
  explicit PdfPageItem(QGraphicsItem *parent = nullptr);
  ~PdfPageItem() override = default;

  /**
   * @brief Set the page image
   * @param image The rendered PDF page
   */
  void setPageImage(const QImage &image);

  /**
   * @brief Check if dark mode (inverted) is enabled
   * @return true if inverted
   */
  bool isInverted() const { return inverted_; }

  /**
   * @brief Set color inversion (dark mode)
   * @param inverted Whether to invert colors
   */
  void setInverted(bool inverted);

private:
  QImage originalImage_;
  bool inverted_;

  void updatePixmap();
};

/**
 * @brief PDF viewing widget with annotation capabilities.
 *
 * PdfViewer extends QGraphicsView to provide PDF viewing with
 * overlay drawing support. It renders PDF pages as a read-only
 * background and allows editable annotations on top.
 *
 * PdfViewer implements the SceneRenderer interface, allowing the
 * same drawing tools to work with both Canvas and PdfViewer.
 */
class PdfViewer : public QGraphicsView, public SceneRenderer {
  Q_OBJECT

public:
  /**
   * @brief Screenshot selection tool type (PDF-specific)
   */
  enum class SpecialTool {
    None,
    ScreenshotSelection // Tool for capturing a rectangle area of the PDF
  };
  Q_ENUM(SpecialTool)

  explicit PdfViewer(QWidget *parent = nullptr);
  ~PdfViewer() override;

  // Document operations
  /**
   * @brief Open a PDF file
   * @param filePath Path to the PDF file
   * @return true if opened successfully
   */
  bool openPdf(const QString &filePath);

  /// Canonical path of the PDF opened with openPdf() (empty when none).
  QString sourcePath() const { return sourcePath_; }

  /**
   * @brief Close the current PDF
   */
  void closePdf();
  /// Finish open text/diagram editors and in-progress path gestures, so
  /// they are recorded (and count as unsaved) before closing or exporting.
  void commitPendingEdits();

  /// A mouse drag is drawing, erasing, moving or capturing. History must not
  /// be replayed underneath it.
  bool hasDragInProgress() const;
  /// Abandon that drag, leaving the page as it was before the press.
  bool cancelDrag();

  /**
   * @brief Check if a PDF is loaded
   * @return true if a PDF is loaded
   */
  bool hasPdf() const;

  /**
   * @brief Get the PDF document
   * @return Pointer to the document
   */
  PdfDocument *document() const { return document_.get(); }

  // Page navigation
  /**
   * @brief Get the current page index
   * @return Current page (0-based)
   */
  int currentPage() const { return currentPage_; }

  /**
   * @brief Get the total number of pages
   * @return Page count
   */
  int pageCount() const;

  /**
   * @brief Go to a specific page
   * @param pageIndex The page index (0-based)
   */
  void goToPage(int pageIndex);

  /**
   * @brief Go to the next page
   */
  void nextPage();

  /**
   * @brief Go to the previous page
   */
  void previousPage();

  /**
   * @brief Go to the first page
   */
  void firstPage();

  /**
   * @brief Go to the last page
   */
  void lastPage();

  // Drawing settings
  /**
   * @brief Set the current drawing tool using ToolManager
   * @param toolType The tool type to use
   */
  void setToolType(ToolManager::ToolType toolType);

  /**
   * @brief Set screenshot selection mode (PDF-specific tool)
   * @param enabled Whether screenshot selection is enabled
   */
  void setScreenshotSelectionMode(bool enabled);

  /**
   * @brief Check if screenshot selection mode is enabled
   * @return true if screenshot selection mode is active
   */
  bool isScreenshotSelectionMode() const {
    return specialTool_ == SpecialTool::ScreenshotSelection;
  }

  /**
   * @brief Get the tool manager
   * @return Pointer to the tool manager
   */
  ToolManager *toolManager() const { return toolManager_; }

  /**
   * @brief Set the pen color
   * @param color The color to use
   */
  void setPenColor(const QColor &color);
  /// Ink opacity (0-255), kept in sync with the canvas opacity slider.
  void setOpacity(int opacity);

  /**
   * @brief Get the current pen color
   * @return The pen color
   */
  QColor penColor() const { return currentPen_.color(); }

  /**
   * @brief Set the pen width
   * @param width Pen width in pixels
   */
  void setPenWidth(int width);

  /**
   * @brief Get the current pen width
   * @return Pen width
   */
  int penWidth() const { return currentPen_.width(); }

  // The remaining style settings of the tool panel. Like colour and width
  // they also apply to selected annotations.
  /// Point size of typed text on the page; 0 follows the brush size.
  void setTextSize(int pointSize);
  /// Colour inside shapes; invalid means the line colour.
  void setShapeFillColor(const QColor &color);
  /// Solid, dashed or dotted outlines for shapes, lines and arrows.
  void setStrokeStyle(Qt::PenStyle style);
  /// Pattern or gradient used by shapes and the fill tool.
  void setFillStyle(Qt::BrushStyle style, bool applyToSelection = true);
  QBrush currentBrush() const override;

  /**
   * @brief Set filled shapes mode
   * @param filled Whether shapes should be filled
   */
  void setFilledShapes(bool filled);
  void setRoundedCorners(bool rounded);

  /**
   * @brief Check if filled shapes mode is enabled (SceneRenderer interface)
   * @return true if shapes are filled
   */
  bool isFilledShapes() const override { return fillShapes_; }

  // View settings
  /**
   * @brief Set dark mode (color inversion)
   * @param enabled Whether to enable dark mode
   */
  void setDarkMode(bool enabled);

  /**
   * @brief Check if dark mode is enabled
   * @return true if dark mode is on
   */
  bool darkMode() const { return darkMode_; }

  /**
   * @brief Set the rendering DPI
   * @param dpi DPI value
   */
  void setRenderDpi(int dpi);

  /**
   * @brief Get the current rendering DPI
   * @return DPI value
   */
  int renderDpi() const { return renderDpi_; }

  // Zoom
  /**
   * @brief Zoom in
   */
  void zoomIn();

  /**
   * @brief Zoom out
   */
  void zoomOut();

  /**
   * @brief Reset zoom to 100%
   */
  void zoomReset();

  /**
   * @brief Set zoom to an explicit percentage
   * @param zoomPercent Zoom percentage (100 = 100%)
   */
  void setZoomPercent(double zoomPercent);

  /**
   * @brief Fit page width to view
   */
  void fitToWidth();

  /**
   * @brief Fit entire page to view
   */
  void fitToPage();

  /**
   * @brief Get the current zoom level
   * @return Zoom as percentage (100.0 = 100%)
   */
  /// Zoom in percent of the page's actual (printed) size.
  double zoomLevel() const;
  /// View scale at which the page appears at its actual size.
  qreal actualSizeZoom() const;

  // Rotation
  /**
   * @brief Rotate page 90° counterclockwise
   */
  void rotatePageLeft();

  /**
   * @brief Rotate page 90° clockwise
   */
  void rotatePageRight();

  /**
   * @brief Get current page rotation in degrees
   * @return Rotation angle (0, 90, 180, or 270)
   */
  int pageRotation() const { return pageRotation_; }

  // Mode
  /**
   * @brief Annotation mode enum
   */
  enum class Mode {
    View,    // View mode: scroll/zoom only, no drawing
    Annotate // Annotate mode: tools active, drawing enabled
  };
  Q_ENUM(Mode)

  /**
   * @brief Set the current mode
   * @param mode View or Annotate mode
   */
  void setMode(Mode mode);

  /**
   * @brief Get the current mode
   * @return Current mode
   */
  Mode mode() const { return mode_; }

  /**
   * @brief Check if in annotate mode
   * @return true if annotate mode is active
   */
  bool isAnnotateMode() const { return mode_ == Mode::Annotate; }

  // Grid
  /**
   * @brief Toggle grid visibility
   */
  void toggleGrid();

  /**
   * @brief Check if grid is visible
   * @return true if grid is visible
   */
  bool isGridVisible() const { return showGrid_; }

  // Text search
  /**
   * @brief Open the search bar (Ctrl+F)
   */
  void openSearch();

  /**
   * @brief Close the search bar and clear highlights
   */
  void closeSearch();

  /**
   * @brief Navigate to the next search match
   */
  void findNext();

  /**
   * @brief Navigate to the previous search match
   */
  void findPrevious();

  // Undo/Redo
  /**
   * @brief Undo the last action
   */
  void undo();

  /**
   * @brief Redo the last undone action
   */
  void redo();

  void setUndoRedoManager(UndoRedoManager *manager);

  /// Commit an unfinished gesture (text being typed, Bezier path, ...).
  void commitActiveGesture();

  void beginActionGroup() override;
  void endActionGroup() override;

  /// Delete the selected annotations on the current page (undoable).
  void deleteSelectedItems();
  /// Select every annotation on the current page.
  void selectAll();
  /// Put resize / rotate handles on the selection (or take them away).
  void updateTransformHandles();

  /**
   * @brief Check if undo is available
   * @return true if can undo
   */
  bool canUndo() const;

  /**
   * @brief Check if redo is available
   * @return true if can redo
   */
  bool canRedo() const;

  // Export
  /**
   * @brief Export the annotated PDF to a file
   * @param filePath Output file path
   * @return true if export succeeded
   */
  bool exportAnnotatedPdf(const QString &filePath);
  /// Whether any page has text that a PDF reader could select.
  bool hasSelectableText() const;
  /// A page with its annotations, as the thumbnails show it.
  QImage renderAnnotatedPage(int pageIndex, int dpi);
  /// Where the search matches of the current page are (scene coordinates).
  QList<QRectF> searchHighlights() const { return currentPageHighlights_; }

  // SceneRenderer interface implementation
  /**
   * @brief Get the graphics scene
   * @return Pointer to the scene
   */
  QGraphicsScene *scene() const override { return scene_; }

  /**
   * @brief Get the current pen for drawing
   * @return Reference to the current pen
   */
  const QPen &currentPen() const override { return currentPen_; }

  /**
   * @brief Get the eraser pen
   * @return Reference to the eraser pen
   */
  const QPen &eraserPen() const override { return eraserPen_; }

  /**
   * @brief Get the background item (the PDF page)
   * @return Pointer to the page item as background
   */
  QGraphicsPixmapItem *backgroundImageItem() const override {
    return pageItem_;
  }

  /**
   * @brief Get the scene controller for item lifecycle management
   * @return Pointer to the SceneController
   */
  SceneController *sceneController() const override { return sceneController_; }

  /**
   * @brief Get the item store for ItemId resolution
   * @return Pointer to the ItemStore
   */
  ItemStore *itemStore() const override {
    return sceneController_ ? sceneController_->itemStore() : nullptr;
  }

  /**
   * @brief Register an item and get its ItemId
   * @param item The item to register
   * @return The assigned ItemId
   */
  ItemId registerItem(QGraphicsItem *item) override {
    return sceneController_ ? sceneController_->addItem(item) : ItemId();
  }

  /**
   * @brief Add a draw action to the undo stack
   * @param item The graphics item that was drawn
   */
  void addDrawAction(QGraphicsItem *item) override;

  /**
   * @brief Add a delete action to the undo stack
   * @param item The graphics item that was deleted
   */
  void addDeleteAction(QGraphicsItem *item) override;

  /**
   * @brief Add a custom action to the undo stack
   * @param action The action to add
   */
  void addAction(std::unique_ptr<Action> action) override;

  /**
   * @brief Notify the renderer that an item was removed from the scene
   * @param item The graphics item that was removed
   */
  void onItemRemoved(QGraphicsItem *item) override;

  /**
   * @brief Set the cursor
   * @param cursor The cursor to set
   */
  void setCursor(const QCursor &cursor) override {
    QGraphicsView::setCursor(cursor);
  }

  /**
   * @brief Get the horizontal scroll bar
   * @return Pointer to the horizontal scroll bar
   */
  QScrollBar *horizontalScrollBar() const override {
    return QGraphicsView::horizontalScrollBar();
  }

  /**
   * @brief Get the vertical scroll bar
   * @return Pointer to the vertical scroll bar
   */
  QScrollBar *verticalScrollBar() const override {
    return QGraphicsView::verticalScrollBar();
  }

signals:
  /**
   * @brief Emitted when a PDF is loaded
   */
  void pdfLoaded();

  /**
   * @brief Emitted when the PDF is closed
   */
  void pdfClosed();

  /**
   * @brief Emitted when the current page changes
   * @param pageIndex New page index
   * @param pageCount Total page count
   */
  void pageChanged(int pageIndex, int pageCount);

  /**
   * @brief Emitted when zoom changes
   * @param zoomPercent Zoom as percentage
   */
  void zoomChanged(double zoomPercent);

  /**
   * @brief Emitted when dark mode changes
   * @param enabled Whether dark mode is enabled
   */
  void darkModeChanged(bool enabled);

  /**
   * @brief Emitted when an error occurs
   * @param message Error message
   */
  void errorOccurred(const QString &message);

  /**
   * @brief Emitted when cursor position changes
   * @param pos Position in scene coordinates
   */
  void cursorPositionChanged(const QPointF &pos);

  /**
   * @brief Emitted when the document is modified
   */
  void documentModified();

  /// The annotations of a page changed (also by undo and redo).
  void annotationsChanged(int pageIndex);

  /**
   * @brief Emitted when a PDF file is dropped on the viewer
   * @param filePath Path to the dropped PDF file
   */
  void pdfFileDropped(const QString &filePath);

  /**
   * @brief Emitted when a screenshot selection is captured
   * @param image The captured image from the PDF
   */
  void screenshotCaptured(const QImage &image);

  /**
   * @brief Emitted when the mode changes
   * @param mode The new mode (View or Annotate)
   */
  void modeChanged(Mode mode);

protected:
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void keyReleaseEvent(QKeyEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;
  void contextMenuEvent(QContextMenuEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void drawBackground(QPainter *painter, const QRectF &rect) override;
  void drawForeground(QPainter *painter, const QRectF &rect) override;
  void resizeEvent(QResizeEvent *event) override;
  void scrollContentsBy(int dx, int dy) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragMoveEvent(QDragMoveEvent *event) override;
  void dragLeaveEvent(QDragLeaveEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  /// The editing text/diagram item under @p viewPos, if any.
  QGraphicsItem *openEditorAt(const QPoint &viewPos) const;
  /// The annotation of the current page under @p viewPos, if any.
  QGraphicsItem *annotationAt(const QPoint &viewPos) const;
  /// @p viewPos, or the closest point within a few pixels that is on an
  /// annotation: thin strokes are only a pixel or two wide on screen.
  QPoint snapToAnnotation(const QPoint &viewPos) const;
  bool isTyping() const;
  void finishInlineEditors();
  void removeScreenshotBand();
  void updateCursor();
  void restoreViewportCursor();
  QPointF constrainedPoint(const QPointF &point,
                           Qt::KeyboardModifiers modifiers) const;
  bool nudgeSelection(const QKeyEvent *event);
  void recordTextEdit(const ItemId &id);
  void applyShapeFill();
  /// Undoably change the look of the selected annotations. Quick repeats of
  /// the same non-empty @p kind (slider drags) form one undo step.
  struct Style;
  void restyleSelection(const QString &kind,
                        const std::function<void(Style &)> &change);
  void searchSomePages();
  /// The current drawing tool may place points on the page only.
  bool drawsOnPage() const;
  QPointF onPage(const QPointF &point) const;
  /// Move the selection back if (part of) it was dragged off the page:
  /// whatever lies outside is not exported.
  void keepSelectionOnPage();
  QList<QGraphicsItem *> selectedAnnotations() const;
  bool selectionWasDragged() const;
  bool selectionToolActive() const;
  void removeTransformHandles();
  void beginResize();
  void finishResize();
  /// Paint a page's annotations; the painter maps scene coordinates.
  void paintAnnotations(QPainter *painter, int pageIndex, bool onPaper);
  /// Scene rectangle of a text rectangle as the search model reports it.
  QRectF textRectInScene(int pageIndex, const QRectF &rect);
  int textRotation(int pageIndex);
  void applyFit();

  bool leftButtonDown_ = false;
  bool ignoreUntilRelease_ = false; ///< rest of a cancelled drag
  QPointF dragStartScene_;
  QPoint selectOffset_; ///< near-miss correction of a selection drag
  Qt::MouseButton viewPanButton_ = Qt::NoButton; ///< button panning the view
  QPoint lastPanPoint_;
  bool spaceHeld_ = false;
  int wheelPageAccum_ = 0; ///< wheel delta past a page edge
  struct Nudge;
  std::shared_ptr<Nudge> nudge_;
  struct Restyle;
  std::shared_ptr<Restyle> restyle_;
  /// Keeps the page fitted while the view or the page size changes.
  enum class Fit { None, Width, Page };
  Fit fit_ = Fit::None;
  TransformHandleItem *handles_ = nullptr;
  struct ShapeState;
  QList<ShapeState> resizeStart_;
  QColor shapeFill_;
  Qt::BrushStyle fillStyle_ = Qt::SolidPattern;
  QHash<int, int> textRotation_; ///< per page, see textRotation()
  bool editorGesture_ = false;   ///< mouse gesture inside an inline editor
  int wheelZoomAccum_ = 0;       ///< Ctrl+wheel delta not yet zoomed
  // Document and overlay management
  std::unique_ptr<PdfDocument> document_;
  QString sourcePath_; ///< canonical path of the open PDF (empty if none)
  std::unique_ptr<PdfOverlayManager> overlayManager_;
  UndoRedoManager *undoRedoManager_ = nullptr;
  PdfPageItem *pageItem_;

  // Scene and tool management
  QGraphicsScene *scene_;
  SceneController *sceneController_;
  ToolManager *toolManager_;
  SpecialTool specialTool_;
  QHash<ItemId, QPointF> moveStartPositions_;    ///< Select-tool drag start
  std::unique_ptr<CompositeAction> actionGroup_; ///< see beginActionGroup()
  bool navigatingForHistory_ = false; ///< goToPage() from an undo/redo

  // Current state
  int currentPage_;
  int renderDpi_;
  int pageRotation_; // Page rotation in degrees (0, 90, 180, 270)
  Mode mode_;        // View or Annotate mode
  bool darkMode_;
  bool showGrid_;
  bool fillShapes_;
  double currentZoom_;
  QPen currentPen_;
  int currentOpacity_ = 255;
  QPen eraserPen_;

  // Drawing state for screenshot selection (special tool)
  QPointF startPoint_;
  QGraphicsRectItem *screenshotSelectionRect_;
  bool dragAccepted_ = false;

  // Constants
  static constexpr int GRID_SIZE = 20;
  static constexpr double ZOOM_FACTOR = 1.15;
  static constexpr double MAX_ZOOM = 10.0;
  static constexpr double MIN_ZOOM = 0.1;
  static constexpr int DEFAULT_DPI = 150;
  static constexpr int EXPORT_DPI = 200;
  static constexpr int MAX_RENDER_DPI = 1200;

  // Private methods
  void renderCurrentPage();
  void setupScene();
  void clearRedoStack();
  void applyZoom(double factor);
  int effectiveRenderDpi() const;
  void captureScreenshot(const QRectF &rect);

  // Search
  void performSearch(const QString &text);
  void navigateToMatch(int index);
  void onSearchResultsChanged();
  void applyViewTransform();
  void updateDragMode();
  void updateSearchHighlights();

  QPdfSearchModel *searchModel_;
  SearchBar *searchBar_;
  int currentMatchIndex_;
  int totalMatchCount_;
  QTimer *searchTimer_ = nullptr;
  int searchNextPage_ = 0;           // next page to search
  int searchStartPage_ = 0;          // page the current search started on
  bool searchUserNavigated_ = false; // user stepped through matches
  QList<QRectF> currentPageHighlights_;
  int highlightedMatchPage_;
  int highlightedMatchIndexOnPage_;
};

#endif // HAVE_QT_PDF

#endif // PDF_VIEWER_H
