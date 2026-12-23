/**
 * @file canvas.h
 * @brief Main drawing canvas widget.
 *
 * The Canvas class provides the primary drawing surface for the application.
 * It uses a QGraphicsView/QGraphicsScene architecture with a modular tool
 * system for different drawing operations.
 */
#ifndef CANVAS_H
#define CANVAS_H

#include "alignment_dialog.h"
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFont>
#include <QGraphicsEllipseItem>
#include <QGraphicsItem>
#include <QGraphicsItemGroup>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPen>
#include <QSet>
#include <QTabletEvent>
#include <QVector>
#include <QWheelEvent>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "../core/action.h"
#include "../core/brush_tip.h"
#include "../core/diagram_layout.h"
#include "../core/item_id.h"
#include "../core/layer.h"
#include "../core/scene_renderer.h"
#include "../core/snap_engine.h"
#include "attachments.h"
#include "region_bar.h"

class BrushStrokeItem;
class ToolManager;
class Tool;
class BezierTool;
class TextOnPathTool;
class TransformHandleItem;
class SceneController;
class ItemStore;
class BusySpinnerOverlay;
class UndoRedoManager;
class ElectronicsElementItem;
class SearchBar;
class WireItem;
struct ExportResult;

/**
 * @brief The main drawing canvas widget.
 *
 * Canvas is a QGraphicsView-based widget that provides the drawing surface.
 * It integrates with the ToolManager for tool-based drawing operations
 * and maintains undo/redo stacks for all actions.
 *
 * Canvas implements the SceneRenderer interface, allowing drawing tools
 * to work with it through a common abstraction.
 */
class RasterLayerItem;
class Canvas : public QGraphicsView, public SceneRenderer {
  Q_OBJECT
  friend class DrawingTools; ///< draws on behalf of AI assistants

public:
  explicit Canvas(QWidget *parent = nullptr);
  ~Canvas();

  // State accessors
  int getCurrentBrushSize() const;
  QColor getCurrentColor() const;
  double getCurrentZoom() const;
  int getCurrentOpacity() const;
  bool isGridVisible() const;
  bool isFilledShapes() const override;
  /// The page has a chosen size (opened image, new, resized or cropped
  /// canvas): exactly that area is exported.
  /// Rename a library symbol (undoable).
  void renameElement(QGraphicsItem *element, const QString &name);
  bool hasPage() const { return pageFixed_; }
  /// Colour inside filled shapes; invalid means "same as the outline".
  QColor shapeFillColor() const { return shapeFill_; }
  /// Point size of new text; 0 means automatic (readable at this zoom).
  int textSize() const { return textSize_; }
  /// An area chosen with the Select Area tool (scene coordinates).
  bool hasArea() const { return !area_.isEmpty(); }
  QPainterPath area() const { return area_; }
  /// New rectangles get rounded corners.
  bool isRoundedCorners() const { return roundedCorners_; }
  bool isSnapToGridEnabled() const;
  bool isSnapToObjectEnabled() const;
  bool isRulerVisible() const;
  bool isMeasurementToolEnabled() const;
  bool isPressureSensitive() const override { return pressureSensitive_; }
  int pixelEraserStrength() const { return qRound(pixelEraserStrength_ * 100); }
  int pixelEraserHardness() const { return qRound(pixelEraserHardness_ * 100); }
  bool isPixelEraserActive() const { return currentShape_ == PixelEraser; }
  bool isObjectEraserActive() const { return currentShape_ == Eraser; }
  int colorSelectTolerance() const { return colorSelectTolerance_; }
  bool isColorSelectContiguous() const { return colorSelectContiguous_; }
  bool hasActiveColorSelection() const;

  // Tool system accessors - implements SceneRenderer interface
  QGraphicsScene *scene() const override { return scene_; }
  const QPen &currentPen() const override { return currentPen_; }
  const QPen &eraserPen() const override { return eraserPen_; }
  QBrush currentBrush() const override { return fillBrush_; }
  const BrushTip &currentBrushTip() const override { return brushTip_; }
  QGraphicsPixmapItem *backgroundImageItem() const override {
    return backgroundImage_;
  }
  QColor backgroundColor() const { return backgroundColor_; }
  SceneController *sceneController() const override { return sceneController_; }
  ItemStore *itemStore() const override;
  ItemId registerItem(QGraphicsItem *item) override;

  // Layer management
  LayerManager *layerManager() const { return layerManager_; }
  /**
   * @brief Called before an operation replaces the whole document (opening a
   *        project); returning false cancels the operation.
   */
  void setDiscardChangesHandler(std::function<bool()> handler) {
    discardChangesHandler_ = std::move(handler);
  }
  /// Commit every open inline text/mermaid editor except @p except.
  void finishInlineEditing(const QGraphicsItem *except = nullptr);
  /**
   * @brief Load a .fspd file, replacing the document (after confirming).
   * @param recovered The file is a crash-recovery snapshot: the document
   *        opens as unsaved work with no file name (so saving asks where
   *        instead of overwriting anything) and documentRecovered() is
   *        emitted instead of documentLoaded().
   */
  bool loadProjectFile(const QString &fileName, bool addToRecentFiles = true,
                       bool recovered = false);
  /// Native project file the document was last opened from / saved to.
  QString currentFilePath() const { return currentFilePath_; }
  void setSuggestedSavePath(const QString &path) { suggestedSavePath_ = path; }
  QString suggestedSavePath() const { return suggestedSavePath_; }
  /**
   * @brief Save the document as a native project to @p fileName.
   *
   * Objects without an editable project format are listed to the user,
   * who can cancel or approve flattening them; failures are reported and
   * leave the document marked modified.
   * @param interactive Show confirmation/error dialogs.
   */
  bool saveProjectTo(const QString &fileName, bool interactive = true);

  // Action management - implements SceneRenderer interface
  void addDrawAction(QGraphicsItem *item) override;
  void addDeleteAction(QGraphicsItem *item) override;
  void addAction(std::unique_ptr<Action> action) override;
  /// Everything recorded until the matching end is undone in one step. Pairs
  /// may be nested.
  void beginActionGroup() override;
  void endActionGroup() override;
  void onItemRemoved(QGraphicsItem *item) override;
  void setUndoRedoManager(UndoRedoManager *manager);

  // SceneRenderer interface methods using QGraphicsView
  void setCursor(const QCursor &cursor) override {
    QGraphicsView::setCursor(cursor);
  }
  QScrollBar *horizontalScrollBar() const override {
    return QGraphicsView::horizontalScrollBar();
  }
  QScrollBar *verticalScrollBar() const override {
    return QGraphicsView::verticalScrollBar();
  }
  void clearRedoStack();

  /**
   * @brief Open an image file as a new document: the page is the image,
   * which becomes a locked object on its own layer, with a drawing layer
   * above it.
   */
  bool openImageDocument(const QString &fileName);
  /**
   * @brief Add an image as an ordinary object centred on @p centre, shrunk
   * (without losing pixels) if it is larger than the page or the view. On an
   * empty drawing without a page the image becomes the page instead.
   */
  QGraphicsPixmapItem *insertImage(const QImage &image, const QPointF &centre,
                                   const QString &name = QString());
  /// The page, or for a drawing without one a rectangle holding all of it.
  QRectF documentRect() const;
  /// Bring @p sceneArea into view, zooming out only if it does not fit.
  void revealRect(const QRectF &sceneArea);
  /// Nobody is looking (a drawing made by an AI assistant): problems are
  /// kept for takeProblem() instead of being shown in a dialog, and files
  /// are not added to the recent ones.
  void setUnattended(bool unattended) { unattended_ = unattended; }
  /// Start afresh, with a page of @p size or, if that is empty, without one.
  void newDrawing(const QSize &size, const QColor &background);
  QString takeProblem() { return std::exchange(problem_, QString()); }
  /// Rearrange the selected shapes, or else all that arrows join, so that
  /// the arrows read well; they keep their direction unless one is given.
  bool tidyDiagram(std::optional<DiagramLayout::Direction> direction);
  /// Choose an area of the drawing in code (tests); the tools do it by drag.
  void setArea(const QPainterPath &area);

signals:
  /// The canvas switched to the Select tool (e.g. after inserting an image).
  void selectionToolRequested();
  void brushSizeChanged(int size);
  void colorChanged(const QColor &color);
  void zoomChanged(double zoomPercent);
  void opacityChanged(int opacity);
  void cursorPositionChanged(const QPointF &pos);
  void filledShapesChanged(bool filled);
  void roundedCornersChanged(bool rounded);
  void gridVisibilityChanged(bool visible);
  void fillBrushChanged(const QBrush &brush);
  void snapToGridChanged(bool enabled);
  void snapToObjectChanged(bool enabled);
  void selectToolWanted(); ///< after drawing, if so set
  void canvasModified();
  /// The document was completely written to its native project file.
  void documentSaved();
  /// A native project replaced the document (it matches its file again).
  void documentLoaded();
  /// A recovery snapshot replaced the document (it is unsaved work).
  void documentRecovered();
  /// A save or export failed; the document keeps its modified state.
  void saveFailed(const QString &message);
  /// Short user-facing hint (e.g. why a tool did nothing).
  void statusMessage(const QString &message);
  void rulerVisibilityChanged(bool visible);
  void measurementToolChanged(bool enabled);
  void measurementUpdated(const QString &measurement);
  void pdfFileDropped(const QString &filePath);
  void pressureSensitivityChanged(bool enabled);
  void brushTipChanged(const BrushTip &tip);

public:
  /**
   * @brief Commit an in-progress multi-click path gesture (Bezier / text on
   * path), if one is running.
   * @return true when a gesture was active and has been committed
   */
  bool finishActiveGesture();

  /**
   * @brief Discard an in-progress multi-click path gesture, if one is running.
   * @return true when a gesture was active and has been discarded
   */
  bool cancelActiveGesture();

  /// True while the left button is drawing, erasing, moving or transforming.
  /// History must not change underneath such a gesture.
  bool hasDragInProgress() const;

public slots:
  /// Rebuild/refresh selection handles, e.g. after undo/redo moved items.
  void updateTransformHandles();
  void setShape(const QString &shapeType);
  void deselectAll();
  void setPenTool();
  void setHighlighterTool();
  /// Object Eraser: deletes whole objects it touches (E).
  void setEraserTool();
  void setObjectEraserTool() { setEraserTool(); }
  /// Pixel Eraser: removes pixels from raster content on the active layer
  /// (images, brush strokes, raster layers) and never deletes objects.
  void setPixelEraserTool();
  /// Pixel Eraser strength (alpha removed per dab) and edge hardness, %.
  void setPixelEraserStrength(int percent);
  void setPixelEraserHardness(int percent);
  void setTextTool();
  void setMermaidTool();
  void setFillTool();
  void setColorSelectTool();
  void setArrowTool();
  void setCurvedArrowTool();
  void setBezierTool();
  void setTextOnPathTool();
  void setPanTool();
  void setWireTool();
  void setPenColor(const QColor &color);
  void setOpacity(int opacity);
  void increaseBrushSize();
  void decreaseBrushSize();
  void clearCanvas();
  void undoLastAction();
  void redoLastAction();
  void copySelectedItems();
  void cutSelectedItems();
  void pasteItems();
  void duplicateSelectedItems();
  void deleteSelectedItems();
  void zoomIn();
  void zoomOut();
  void zoomReset();
  /// Show the whole drawing, never magnified beyond 100% (Shift+1).
  void zoomToFit();
  /// Solid, dashed or dotted outlines for shapes, lines and straight arrows.
  void setStrokeStyle(Qt::PenStyle style);
  void setDiamondTool() { setShape("Diamond"); }
  /// Mirror the selection about its centre (Shift+H / Shift+V).
  /// Turn the whole page by quarter turns (positive: clockwise).
  void rotatePage(int quarterTurns);
  void rotatePageClockwise() { rotatePage(1); }
  void rotatePageCounterClockwise() { rotatePage(-1); }
  void flipPageHorizontally() { flipPage(true); }
  void flipPageVertically() { flipPage(false); }
  void flipSelectionHorizontally() { flipSelection(true); }
  void flipSelectionVertically() { flipSelection(false); }
  /// Export dialog (images, PDF, SVG); a .fspd choice saves the project.
  void saveToFile();
  void openFile();
  /// Save As for the native project format.
  void saveProject();
  /// Save to the current project file, or ask for one (Ctrl+S).
  void saveDocument();
  void openProject();
  void newCanvas(int width, int height, const QColor &bgColor);
  void toggleGrid();
  void toggleFilledShapes();
  /// Rounded or square corners, for new and selected rectangles.
  void toggleRoundedCorners();
  void setFillStyle(Qt::BrushStyle style, bool applyToSelection = true);
  void setFillBrush(const QBrush &brush);
  void toggleSnapToGrid();
  void toggleSnapToObject();
  void toggleRuler();
  void toggleMeasurementTool();
  void togglePressureSensitivity();
  void setBrushTip(const BrushTip &tip);
  void lockSelectedItems();
  void unlockSelectedItems();
  void selectAll();
  void groupSelectedItems();
  void ungroupSelectedItems();
  void bringToFront();
  void bringForward();
  void sendBackward();
  void sendToBack();
  void exportSelectionToSVG();
  void exportSelectionToPNG();
  void exportSelectionToJPG();
  void exportSelectionToWebP();
  void exportSelectionToTIFF();
  void exportToPDF();
  void extractColorSelectionToNewLayer();
  void clearColorSelection();
  void setColorSelectTolerance();
  void toggleColorSelectContiguous();
  void openRecentFile(const QString &filePath);
  void addImageFromScreenshot(const QImage &image);
  void scaleSelectedItems();
  void rotateSelectedItems();
  /// Whether drawing one shape or arrow goes back to the Select tool.
  void setReturnToSelect(bool enabled) { returnToSelect_ = enabled; }
  /// Look for text in the drawing (Ctrl+F).
  void openFind();
  void alignSelectedItems();
  void tidyDiagram() { tidyDiagram(std::nullopt); }
  /// Line up, space out or turn the selected objects.
  void alignSelection(AlignmentMode mode);
  void changeColorOfSelectedItems();
  void perspectiveTransformSelectedItems();
  void scaleActiveLayer();
  void resizeCanvas();
  void applyBlurToSelection();
  void applySharpenToSelection();
  void applyScanDocumentToSelection();
  void applyColorCurvesToSelection();
  void exportSingleElementToPNG();
  /// Pick an image file and add it to the drawing (Ctrl+Shift+I).
  void insertImageFile();
  /// Put the selection, or else the whole drawing, on the clipboard as a
  /// picture.
  void copyAsImage();
  void setShapeFillColor(const QColor &color);
  void setTextSize(int pointSize);
  /// Select Area: rectangle, or freehand outline.
  void setAreaTool() { setShape("Area"); }
  void setFreeAreaTool() { setShape("FreeArea"); }
  void clearArea();
  void runAreaCommand(RegionBar::Command command);
  void placeElement(const QString &elementId);
  /// Add a library element centred on @p sceneCenter (e.g. a drop).
  void placeElementAt(const QString &elementId, const QPointF &sceneCenter);

protected:
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void keyReleaseEvent(QKeyEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;
  void tabletEvent(QTabletEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void drawBackground(QPainter *painter, const QRectF &rect) override;
  void drawForeground(QPainter *painter, const QRectF &rect) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragMoveEvent(QDragMoveEvent *event) override;
  void dragLeaveEvent(QDragLeaveEvent *event) override;
  void dropEvent(QDropEvent *event) override;
  void contextMenuEvent(QContextMenuEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void scrollContentsBy(int dx, int dy) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  bool isSelectableCanvasItem(const QGraphicsItem *item) const;
  /// The object a press at @p viewPos means. An unfilled shape pressed away
  /// from its outline gives way to an object lying inside it, and an arrow
  /// counts only where it is drawn; @p overridden is set when Qt's own pick
  /// would differ for either reason.
  QGraphicsItem *
  selectableCanvasItemAtViewportPos(const QPoint &viewPos,
                                    bool *overridden = nullptr) const;
  /// An unselected arrow whose empty bounding box is all that is at
  /// @p viewPos within @p radiusPx.
  bool missesArrow(const QGraphicsItem *item, const QPoint &viewPos,
                   int radiusPx) const;
  QGraphicsItem *selectableCanvasItemNearViewportPos(const QPoint &viewPos,
                                                     int radiusPx) const;
  QGraphicsItem *movableCanvasItemNearViewportPos(const QPoint &viewPos,
                                                  int radiusPx) const;

  // Enums
  enum ShapeType {
    Line,
    Rectangle,
    Circle,
    Pen,
    Highlighter,
    Eraser,
    Selection,
    LassoSelection,
    Text,
    Mermaid,
    Fill,
    ColorSelect,
    Arrow,
    Pan,
    CurvedArrow,
    Bezier,
    TextOnPath,
    Wire,
    PixelEraser,
    Diamond,
    Area,
    FreeArea
  };

  // Member variables
  QGraphicsScene *scene_;
  SceneController *sceneController_;
  LayerManager *layerManager_;
  int wheelZoomAccum_ = 0; ///< Partial Ctrl+wheel delta (1/8 degrees)
  std::function<bool()> discardChangesHandler_;
  QPen currentPen_;
  QPen eraserPen_;
  QBrush fillBrush_;
  ShapeType currentShape_;
  QPointF startPoint_;
  QPointF lastPanPoint_;
  QGraphicsItem *tempShapeItem_;
  QGraphicsPathItem *currentPath_;
  QColor backgroundColor_;
  QGraphicsEllipseItem *eraserPreview_;
  /// Always null now that an opened picture is an ordinary locked object;
  /// the checks against it can go when the tools stop asking for it.
  QGraphicsPixmapItem *backgroundImage_;
  QString currentFilePath_;
  /// Where "Save As" starts when the document has no file yet (e.g. the
  /// original location of a recovered document).
  QString suggestedSavePath_;
  QList<ItemId> selectionOrder_; ///< selected items, oldest first
  /// Manager our snapshot-reclaiming discard listener is registered with.
  UndoRedoManager *discardListenerManager_ = nullptr;

  // Transform handles for selected items
  QList<TransformHandleItem *> transformHandles_;

  /// Clipboard: scene units per pixel of a copied picture.
  static constexpr const char *kPictureScaleMime =
      "application/x-fspd-picture-scale";

  // Page (canvas_image.cpp)
  bool pageFixed_ = false;
  /// Give an empty document a page of @p size.
  void setPage(const QSize &size);
  QGraphicsPixmapItem *addImageItem(const QImage &image, Layer *layer);
  /// The document holds nothing the user has made or placed.
  bool isDocumentEmpty() const;
  void showWholePage();
  /// Turn a legacy backdrop (old project files) into a locked layer object.
  void adoptBaseImage(const QPixmap &pixmap, const QPointF &pos, bool visible);
  QImage renderDocumentArea(const QRectF &area,
                            const QList<QGraphicsItem *> &only) const;
  QColor shapeFill_;
  bool roundedCorners_ = false;
  qreal newCornerRadius() const;
  int textSize_ = 0;
  int newTextSize() const;
  QBrush newShapeBrush() const;

  // Scrolling without edges (canvas_view.cpp)
  QRectF room_;        ///< what can be scrolled to; null: just the page
  QRectF drawnBounds_; ///< of the whole drawing, when !roomStale_
  bool roomStale_ = true;
  bool roomScheduled_ = false;
  bool updatingRoom_ = false;
  /// Make room to scroll around the drawing, the view and @p destination.
  void updateRoom(const QRectF &destination = QRectF());
  void scheduleRoomUpdate();

  void selectWhatWasDrawn();
  bool returnToSelect_ = false;
  ItemId lastDrawn_;

  // Finding text (canvas_find.cpp)
  SearchBar *findBar_ = nullptr;
  QList<Attachments::ItemRef> found_; ///< what matches, in reading order
  int foundAt_ = 0;                   ///< the one being shown
  /// Search again; @p show also goes to the first match.
  void updateFind(bool show);
  void showFound(int step);
  void drawFound(QPainter *painter);

  bool unattended_ = false;
  QString problem_;
  /// Show a problem, or keep it if nobody is there to read it.
  void reportProblem(const QString &title, const QString &text);

  std::unique_ptr<CompositeAction> actionGroup_; ///< see beginActionGroup()
  int actionGroupDepth_ = 0;

  // Select Area tool (canvas_area.cpp)
  QPainterPath area_;
  ItemId liftedPiece_; ///< what the last drag cut out, while area_ follows it
  QVector<QPointF> areaPoints_; ///< outline being dragged
  bool drawingArea_ = false;
  QPointF areaPressPos_; ///< scene position of the press
  RegionBar *regionBar_ = nullptr;
  /// Pixels of the area being dragged to a new place.
  struct Lift {
    bool pending = false; ///< pressed inside the area, not yet moved
    ItemId piece;
    QPointF start;      ///< pointer position at the press
    QPointF pieceStart; ///< where the lifted part started
    QPainterPath areaStart;
    std::unique_ptr<CompositeAction> action;
  };
  Lift lift_;
  bool isAreaTool() const {
    return currentShape_ == Area || currentShape_ == FreeArea;
  }
  void areaPress(const QPointF &scenePos);
  void areaMove(const QPointF &scenePos, Qt::KeyboardModifiers modifiers);
  void areaRelease(const QPointF &scenePos);
  void cancelAreaDrag();
  void placeRegionBar();
  void drawArea(QPainter *painter) const;
  /// The painted pixels of the active layer, if the area covers some: area
  /// commands then work on the paint rather than a picture under it.
  RasterLayerItem *paintInArea() const;
  /// The covered paint as a picture object of its own.
  QGraphicsPixmapItem *liftPaint(RasterLayerItem *paint, CompositeAction &undo);
  void erasePaintInArea(RasterLayerItem *paint, CompositeAction &undo);
  void flipPage(bool horizontal);
  void positionSelection(AlignmentMode mode);
  /// Move everything by @p toNew and give the page its @p newSize.
  void transformPage(const QTransform &toNew, const QSize &newSize);
  /// The pictures a filter works on: those selected, or else the opened
  /// photo.
  QList<QGraphicsPixmapItem *> filterTargets() const;
  /// Fill the area of like colour around @p point, in the active paint layer
  /// or in the picture there. False when a drawn object is what was clicked.
  bool bucketFill(const QPointF &point);
  /// Images the area covers, topmost first, that may be edited.
  QList<QGraphicsPixmapItem *> imagesInArea() const;
  /// The covered part of @p source as a new object above it.
  QGraphicsPixmapItem *liftPiece(QGraphicsPixmapItem *source,
                                 CompositeAction &undo);
  /// @p cutFrom: where @p pixels begin within the old ones, if cut smaller.
  bool editImagePixels(QGraphicsPixmapItem *image, const QImage &pixels,
                       CompositeAction &undo, const QPoint &cutFrom = QPoint());
  void copyArea();
  void cropToArea();
  /// A pixelated or blurred copy of the whole area, to lay over drawings in
  /// it (whose pixels can't be changed). Null if only pictures are there.
  QImage hiddenCopyOfArea(bool blur) const;
  /// Lay @p cover, as made by hiddenCopyOfArea(), over the area.
  void coverArea(const QImage &cover, CompositeAction &undo);

  // The ends of a selected line or arrow can be dragged
  // (canvas_connectors.cpp).
  struct EndDrag {
    ItemId connector;
    bool tip = false; ///< the far end, where an arrow's head is
    QLineF before;
    QPointF grab; ///< from the pointer to the end, when picked up
  };
  std::optional<EndDrag> endDrag_;
  /// A press on the empty inside of a frame (a box around other objects),
  /// which may turn into a rubber band over what it holds.
  ItemId framePress_;
  bool isOpenFrameAt(const QGraphicsItem *item, const QPoint &viewPos) const;
  /// Outlines of the shapes the arrow being drawn or dragged will hold.
  QList<QPainterPath> attachHints_;
  bool endCursorShown_ = false;
  /// The selection, if it is one line or arrow that may be edited.
  QGraphicsItem *soleConnector() const;
  /// Which end of soleConnector() is under @p viewportPos.
  std::optional<bool> connectorEndAt(const QPoint &viewportPos) const;
  bool beginEndDrag(const QPoint &viewportPos);
  void moveEndDrag(const QPointF &scenePos, Qt::KeyboardModifiers modifiers);
  void finishEndDrag();
  void cancelEndDrag();
  void updateEndCursor(const QPoint &viewportPos);
  void setAttachHints(const QList<QPainterPath> &outlines);
  qreal attachTolerance() const;
  /// @p end turned to a multiple of 45 degrees about @p start.
  static QPointF constrainedLineEnd(const QPointF &start, const QPointF &end);
  void drawConnectorOverlay(QPainter *painter) const;

  // Diagrams (canvas_diagram.cpp): arrows and labels follow their shapes.
  std::shared_ptr<Attachments::Session> attach_;
  /// Tells an attachment session which objects must stay where they are.
  std::function<bool(QGraphicsItem *)> lockCheck() const {
    return [this](QGraphicsItem *item) { return isItemLocked(item); };
  }
  void beginAttachments(const QList<QGraphicsItem *> &moving);
  void updateAttachments();
  /// Add what the arrows and labels did to @p undo, ending the session.
  void finishAttachments(CompositeAction &undo);
  void cancelAttachments();
  /// @p items with the labels of the shapes among them, which go where the
  /// shapes go: deleted, copied, grouped and restacked together.
  QList<QGraphicsItem *> withLabels(const QList<QGraphicsItem *> &items) const;
  /// The shape @p text is the label of, or null.
  QGraphicsItem *shapeLabelledBy(const QGraphicsItem *text) const;
  /// Change the words of a label inside a group. False if there is none
  /// under @p viewportPos.
  bool editGroupedText(const QPoint &viewportPos);
  void applyShapeFill(const QColor &color);
  /// Double-click on a shape: write (or edit) the text in its middle.
  void editShapeLabel(QGraphicsItem *shape);
  /// Write beside the middle of a line or arrow.
  void editLineLabel(QGraphicsItem *line);
  /// Double-click on a library symbol: ask for its name. False if @p item
  /// is not a symbol.
  bool editElementName(QGraphicsItem *item);
  /// Labels that are kept centred while their text is edited.
  struct LabelAnchor {
    ItemId shape;
    QPointF offset; ///< of the writing from the middle of the shape
  };
  QHash<ItemId, LabelAnchor> labelShapes_; ///< by text
  /// Note whether @p text is the label of a shape, before it is edited.
  void rememberLabel(QGraphicsItem *text);
  void recentreLabel(const ItemId &text);

  // Constants
  static constexpr int MAX_BRUSH_SIZE = 150;
  static constexpr int MIN_BRUSH_SIZE = 1;
  static constexpr int BRUSH_SIZE_STEP = 2;
  static constexpr double ZOOM_FACTOR = 1.15;
  static constexpr double MAX_ZOOM = 10.0;
  static constexpr double MIN_ZOOM = 0.1;
  static constexpr int GRID_SIZE = 20;
  static constexpr int RULER_SIZE = 25;

  // State variables
  double currentZoom_ = 1.0;
  int currentOpacity_ = 255;
  bool showGrid_ = false;
  bool isPanning_ = false;
  bool fillShapes_ = false;
  bool snapToGrid_ = false;
  bool snapToObject_ = false;
  bool showRuler_ = false;
  bool measurementToolEnabled_ = false;
  int duplicateOffset_ = 20;
  bool dragAccepted_ = false;
  bool curvedArrowAutoBendEnabled_ = true;
  bool curvedArrowManualFlip_ = false;
  bool curvedArrowShiftWasDown_ = false;
  bool trackingSelectionMove_ = false;
  int colorSelectTolerance_ = 32;
  bool colorSelectContiguous_ = true;
  ItemId colorSelectionItemId_;
  QImage colorSelectionMask_;
  bool colorSelectionHasPixels_ = false;
  /// The selection is on the opened base photo, which is not in the item store.
  bool colorSelectionOnBase_ = false;
  QGraphicsPixmapItem *colorSelectionOverlay_ = nullptr;
  QHash<ItemId, QPointF> selectionMoveStartPositions_;

  // Lasso selection state
  QGraphicsPathItem *lassoPathItem_ = nullptr;
  QVector<QPointF> lassoPoints_;
  bool lassoDrawing_ = false;

  // Drawing state
  QVector<QPointF> pointBuffer_;
  QPointF previousPoint_;
  QPointF measurementStart_;

  // Pressure sensitivity state
  bool pressureSensitive_ = false;
  qreal tabletPressure_ = 1.0;
  bool tabletActive_ = false;
  QVector<qreal> pressureBuffer_;
  QPainterPath pressureCommitted_; ///< Frozen start of a long pressure stroke
  QPainterPath pressureOutline(int begin, int end) const;

  // Eraser gesture: one composite undo entry per stroke sweep
  std::unique_ptr<CompositeAction> eraserStrokeAction_;

  // Pixel Eraser gesture: every raster target touched so far, with its
  // state before the gesture (tiles are recorded by the surface itself).
  struct PixelEraseTarget {
    bool tiled = false;
    QImage before;
    QImage working;
  };
  QHash<ItemId, PixelEraseTarget> pixelEraseTargets_;
  bool pixelEraseActive_ = false;
  bool pixelEraseHasLast_ = false;
  QPointF pixelEraseLast_;
  QPainterPath pixelErasePrevDab_; ///< last hard capsule, not re-erased
  bool pixelEraseHinted_ = false;
  bool rasterVectorHintShown_ = false; ///< see mousePressEvent
  qreal pixelEraserStrength_ = 1.0;
  qreal pixelEraserHardness_ = 1.0;
  void beginPixelErase();
  void pixelEraseAt(const QPointF &scenePos);
  void endPixelErase(bool discard = false);

  // Painting on a raster layer (Pen tool with a Raster layer active).
  ItemId rasterStrokeItemId_;
  bool rasterStrokeCreated_ = false;
  bool rasterStrokeActive_ = false;
  QPointF rasterStrokeLast_;
  QPen rasterStrokePen_; ///< pen of the stroke in progress
  bool beginRasterStroke(const QPointF &scenePos, const QPen &pen);
  void continueRasterStroke(const QPointF &scenePos);
  void endRasterStroke(bool discard = false);

  // Brush tip
  BrushTip brushTip_;
  /// Pen stroke in progress with a non-round tip.
  BrushStrokeItem *currentStroke_ = nullptr;

  // Undo/Redo stacks (using vector for move-only types)
  std::vector<std::unique_ptr<Action>> undoStack_;
  std::vector<std::unique_ptr<Action>> redoStack_;
  UndoRedoManager *undoRedoManager_ = nullptr;

  // Private methods
  void updateEraserPreview(const QPointF &position);
  void hideEraserPreview();
  void beginEraseStroke();
  void endEraseStroke(bool discard = false);
  void addPoint(const QPointF &point);
  void addPressurePoint(const QPointF &point, qreal pressure);
  void eraseAt(const QPointF &point);
  /// Delete the objects touched by @p dab, skipping @p protectedItems.
  void eraseDab(const QPainterPath &dab,
                const QSet<QGraphicsItem *> &protectedItems);
  bool eraseHasLast_ = false;
  /// Pictures with things drawn on them when the eraser gesture started.
  QSet<QGraphicsItem *> eraseBackdrops_;
  QSet<QGraphicsItem *> annotatedImages() const;
  QPointF eraseLast_; ///< previous sample of the eraser sweep
  /// Switch to black or white ink if the pen matches the canvas colour.
  void ensurePenContrast();
  /// Apply the current eraser width to the preview, keeping its centre.
  void resizeEraserPreview();
  void applyZoom(double factor);
  void fillAt(const QPointF &point);
  void drawArrow(const QPointF &start, const QPointF &end, bool attach = true);
  void drawCurvedArrow(const QPointF &start, const QPointF &end,
                       Qt::KeyboardModifiers modifiers = Qt::NoModifier);
  /// Start typing a new text object, centred on @p shape if given.
  void createTextItem(const QPointF &position, QGraphicsItem *shape = nullptr);
  void createMermaidItem(const QPointF &position);
  void loadDroppedImage(const QString &filePath, const QPointF &dropPosition);
  void exportToPDFWithFilename(const QString &fileName);
  void reportExportResult(const QString &fileName, const ExportResult &result);
  bool selectByColorAt(const QPointF &scenePoint,
                       Qt::KeyboardModifiers modifiers);
  QGraphicsPixmapItem *findPixmapItemAt(const QPointF &scenePoint) const;
  QImage createColorSelectionMask(const QImage &image, const QPoint &seed,
                                  int tolerance, bool contiguous) const;
  void refreshColorSelectionOverlay();
  void resetColorSelection();
  QGraphicsPixmapItem *colorSelectionSource() const;
  // Export helpers
  QList<QGraphicsItem *> documentItems() const;
  QList<QGraphicsItem *> exportableSelection() const;
  static QRectF visibleBounds(const QList<QGraphicsItem *> &items);
  QRectF documentExportRect(const QList<QGraphicsItem *> &items) const;
  void renderItems(QPainter *painter, const QRectF &target,
                   const QRectF &source, const QList<QGraphicsItem *> &items);
  QImage renderItemsToImage(const QList<QGraphicsItem *> &items,
                            const QRectF &source, QImage::Format format,
                            const QColor &fill);
  void exportSelectionImage(const QString &title, const QString &filter,
                            const char *format, QImage::Format imageFormat,
                            const QColor &fill);
  QPointF snapToGridPoint(const QPointF &point) const;
  QPointF snapPoint(const QPointF &point,
                    const QSet<QGraphicsItem *> &excludeItems = {});
  QPointF calculateSmartDuplicateOffset() const;
  void drawRuler(QPainter *painter, const QRectF &rect);
  QString calculateDistance(const QPointF &p1, const QPointF &p2) const;
  void clearTransformHandles();
  void applyResizeToOtherItems(QGraphicsItem *sourceItem, qreal scaleX,
                               qreal scaleY, const QPointF &anchor);
  void applyRotationToOtherItems(QGraphicsItem *sourceItem, qreal angleDelta,
                                 const QPointF &center);
  void savePreTransformStates();
  void createTransformUndoActions();
  std::unique_ptr<DrawAction> prepareDrawAction(QGraphicsItem *item);
  /// Recreate the wires of a copied selection between the copies, which must
  /// be in the order of the non-wire entries of @p array.
  QList<QGraphicsItem *> addWireCopies(const QJsonArray &array,
                                       const QList<QGraphicsItem *> &copies);
  /// Paste the clipboard centred on @p scenePos.
  void pasteAt(const QPointF &scenePos);
  QPointF lastPastePos_;
  int pasteRepeat_ = -1; ///< pastes already made at lastPastePos_, less one
  /**
   * @brief Record a finished re-edit of an object's text. An object left
   *        without any text would be invisible, so it is removed instead.
   */
  void recordTextEdit(const ItemId &id, const QString &description,
                      const QString &oldText, const QString &newText,
                      const std::function<void(const QString &)> &apply);
  std::unique_ptr<DeleteAction> prepareDeleteAction(QGraphicsItem *item);
  /// Delete objects with their labels and wires, as one undo step.
  void deleteItems(const QList<QGraphicsItem *> &items);
  bool hasNonNormalBlendModes() const;
  void importSvg(const QString &filePath, const QPointF &position = QPointF());

  // Pre-transform state for undo/redo of all selected items
  struct ItemPreTransformState {
    ItemId id;
    QTransform transform;
    QPointF pos;
    QFont font;
    bool isTextItem = false;
    QVariant geometry; ///< of a shape, line or arrow; see TransformHandleItem
  };
  /// The one box around several selected objects, if it is showing.
  TransformHandleItem *selectionBox() const;
  void addTransformHandle(const ItemId &id);
  QList<ItemPreTransformState> preTransformStates_;
  /// Selected labels that follow their selected object during a transform.
  QSet<QGraphicsItem *> followingLabels_;
  void restorePreTransformStates();

  // Snap engine and visual guides
  SnapEngine snapEngine_;
  SnapResult lastSnapResult_;
  bool hasActiveSnap_ = false;

  // Progress overlay for long-running operations
  BusySpinnerOverlay *busySpinner_ = nullptr;
  void showBusySpinner(const QString &text);
  void hideBusySpinner();

  // Wire-drawing state
  ElectronicsElementItem *wireSrcElem_ = nullptr;
  int wireSrcPin_ = -1;
  QGraphicsPathItem *wireTempPath_ = nullptr;    // Manhattan-routed preview
  QGraphicsEllipseItem *pinHighlight_ = nullptr; // hover highlight ring
  void cleanupTransientToolState();
  /// Throw away the drag in progress, restoring what it already changed.
  bool cancelDrag();
  /// Move the selection with an arrow key; holding the key is one undo step.
  bool nudgeSelection(const QKeyEvent *event);
  struct Nudge {
    QHash<ItemId, QPair<QPointF, QPointF>> positions; ///< before, after
    std::shared_ptr<Attachments::Session> attached;
  };
  std::shared_ptr<Nudge> nudge_;
  // Temporary panning with the middle button or Space+drag, in any tool.
  bool spaceHeld_ = false;
  Qt::MouseButton viewPanButton_ = Qt::NoButton;
  void panBy(const QPoint &viewDelta);
  /// Resize the shape preview, applying Shift (square / 15°) and Alt
  /// (from the centre). Returns the resulting end point.
  QPointF updateShapePreview(const QPointF &end,
                             Qt::KeyboardModifiers modifiers);
  /// Pen, fill and text colour of one drawn part of a (grouped) object.
  struct Style {
    QPen pen;
    QBrush brush;
    QColor text;
    bool takesStrokeStyle = false;
    bool takesFill = false;
    bool isLabel = false; ///< text written inside a selected shape
    QColor ground;        ///< for a label: that shape's line colour
    bool highlighter = false;
    bool fixedAlpha = false; ///< opacity is baked into pixels
    qreal picture = -1;      ///< own opacity of a picture; -1 for others
    qreal corner = -1;       ///< corner radius of a box; -1 for others
  };
  struct Restyle {
    struct Part {
      ItemId id;
      QList<int> childPath; ///< empty for the item itself
      Style before, after;
    };
    QString kind;
    QList<Part> parts;
    QElapsedTimer age;
  };
  std::shared_ptr<Restyle> restyle_;
  /**
   * @brief Apply @p change to every selected object as one undo step.
   *
   * Quick successive changes of the same non-empty @p kind (dragging the
   * opacity slider, holding ']') extend that step. @p labels (each with its
   * shape's line colour) are restyled along with it.
   */
  void
  restyleSelection(const QString &kind,
                   const std::function<void(Style &)> &change,
                   const QList<QPair<QGraphicsItem *, QColor>> &labels = {});
  /// Keys belong to an open inline editor.
  bool isTyping() const;
  Qt::PenStyle strokeStyle_ = Qt::SolidLine;
  /// The current pen with the chosen stroke style, for outlined shapes.
  QPen shapePen() const;
  void flipSelection(bool horizontal);
  /// Alt+drag: leave the dragged objects in place and drop copies instead.
  bool duplicateDraggedItems();
  /// Put the selection on @p mime as a picture for other applications.
  void addSelectionImage(QMimeData *mime);
  bool isSelectionTool() const {
    return currentShape_ == Selection || currentShape_ == LassoSelection;
  }
  bool leftButtonDown_ = false;
  /// The rest of this press (moves and release) is to be ignored.
  bool ignoreUntilRelease_ = false;
  QPoint lastDragPos_; ///< pointer position while the left button is held
  Qt::KeyboardModifiers lastDragModifiers_ = Qt::NoModifier;
  // A selection drag that started just beside its object: Qt grabbed
  // nothing, so the canvas moves the selection itself.
  bool nearDrag_ = false;
  bool nearDragMoved_ = false;
  QPointF nearDragOrigin_;
  QPoint nearDragPressPos_;
  QPoint bandPressPos_; ///< where a rubber band started
  /// Put an item at @p index of its layer's stack (no-op for -1).
  void moveToLayerIndex(const ItemId &id, int index);
  /// Drop arrows a rubber band touched only by their empty bounding box.
  void deselectMissedArrows(const QRect &band);
  /// Complete the drag in progress as if the button had been released.
  void finishHeldGesture();
  /// Record a selection move/resize in progress before editing the document.
  void settleSelectionDrag();
  /// A modifier key changed during a drag: redo the last move with it.
  void applyDragModifiers(Qt::KeyboardModifiers modifiers);
  /// Record a pending selection drag as one undoable move.
  void commitSelectionMove();
  /// Lock or unlock items (data + interaction flags), without history.
  void setItemsLocked(const QList<ItemId> &ids, bool locked);
  /// Apply a lock change and record it as one undoable step.
  void recordLockChange(const QList<ItemId> &ids, bool locked);
  /// Tools that add new items to the active layer.
  static bool createsItems(ShapeType shape);
  /// False (with a status message) when the active layer is hidden/locked.
  bool activeLayerAcceptsNewItems();
  /// Remove every item and the undo history without asking.
  void resetDocument();
  /// fitInView() that keeps currentZoom_ and the zoom display in sync.
  void fitRectInView(const QRectF &rect);
  /// True if @p item (or its top-level group) or its layer is locked.
  bool isItemLocked(QGraphicsItem *item) const;
  bool isLayerLocked(QGraphicsItem *item) const;

  /**
   * @brief Drop every in-progress drawing gesture and its preview items.
   *
   * Called before the scene is torn down (clear / new / load) so no tool is
   * left holding a pointer to an item the teardown is about to delete.
   */
  void abortInProgressDrawing();

  // Multi-click path tools (Bezier, text-on-path). These are the shared
  // Tool implementations also used by PdfViewer; the canvas drives them
  // directly instead of duplicating their logic.
  std::unique_ptr<BezierTool> bezierTool_;
  std::unique_ptr<TextOnPathTool> textOnPathTool_;
  Tool *activePathTool_ = nullptr;
  Tool *pathToolFor(ShapeType shape);
  ElectronicsElementItem *findElectronicsElementNear(const QPointF &scenePos,
                                                     int &pinIndex) const;
  bool wireAlreadyExists(ElectronicsElementItem *a, int ap,
                         ElectronicsElementItem *b, int bp) const;
};

#endif // CANVAS_H
