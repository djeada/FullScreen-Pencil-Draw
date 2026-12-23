// main_window.h
#ifndef MAIN_WINDOW_H
#define MAIN_WINDOW_H

#include <QComboBox>
#include <QMainWindow>
#include <QMenu>
#include <QSpinBox>
#include <QSplitter>
#include <memory>

class DrawingTools;
class WindowLink;
class Canvas;
class ToolPanel;
class LayerPanel;
class ElementBankPanel;
class AutoSaveManager;
class UndoRedoManager;
class SideTabBar;
class QLabel;
class QAction;
class QToolBar;
class QCloseEvent;

#ifdef HAVE_QT_PDF
class PdfViewer;
class PageThumbnailPanel;
class QFrame;
#endif

class MainWindow : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(QWidget *parent = nullptr);
  ~MainWindow();

  /// Open a project, image, SVG or (when built in) PDF given on the command
  /// line or by a file-manager "Open with".
  void openPath(const QString &path);
  /// Show full screen, or maximized if the user last left full screen.
  void showAtStartup();

protected:
  void closeEvent(QCloseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void showEvent(QShowEvent *event) override;
  /// Keeps the tool keys working when a list or drop-down has the keyboard.
  bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
  void onHistorySettings();
  void onSave();
  void toggleFullScreen();
  void onBrushSizeChanged(int size);
  void onColorChanged(const QColor &color);
  void onZoomChanged(double zoom);
  void onOpacityChanged(int opacity);
  void onCursorPositionChanged(const QPointF &pos);
  void onFilledShapesChanged(bool filled);
  void onRoundedCornersChanged(bool rounded);
  /// Let AI assistants use the drawing in this window (src/mcp).
  void setAssistantsAllowed(bool allowed);
  void showAssistantSetup();
  void restoreAssistantAccess(); ///< as it was left last time
  /// Any command, tool or symbol by name (Ctrl+K).
  void showCommandPalette();
  void onFind(); ///< in the PDF if one is open, or else in the drawing
  void onSnapToGridChanged(bool enabled);
  void onSnapToObjectChanged(bool enabled);
  void onRulerVisibilityChanged(bool visible);
  void onMeasurementToolChanged(bool enabled);
  void onMeasurementUpdated(const QString &measurement);
  void onNewCanvas();
  void onEditDelete();
  void onEditSelectAll();
  void onEditCut();
  void onEditCopy();
  void onEditPaste();
  void onEditDuplicate();
  void onZoomIn();
  void onZoomOut();
  void onZoomReset();
  void onToggleTheme();
  void onRecentFilesChanged();
  /// File > Open: images, projects, SVG and PDF alike, routed by openPath().
  void onOpenFile();
  void openRecentFile();
  void onAutoSavePerformed(const QString &path);

#ifdef HAVE_QT_PDF
  // PDF viewer slots
  void onOpenPdf();
  void onClosePdf();
  void onPdfPageChanged(int pageIndex, int pageCount);
  void onPdfZoomChanged(double zoom);
  void onPdfDarkModeChanged(bool enabled);
  void onExportAnnotatedPdf();
  void onPdfFileDropped(const QString &filePath);
  void swapPanelOrder(); // Swap the order of canvas and PDF panel
#endif

private:
  /// Offer to save unsaved drawing changes; false means "cancel".
  bool maybeSaveChanges();
  /// Confirm discarding unexported PDF annotations; false means "cancel".
  bool maybeDiscardPdfAnnotations();
  void markOwnerDirty(const void *owner);
  void commitGesturesBeforeHistory();
  bool pdfIsActive() const;
  /// A mouse gesture is running on the canvas or the PDF.
  bool dragInProgress() const;
  enum class ActiveSurface { Canvas, Pdf };
  /// Show the ink colour of the surface being drawn on in the tool panel.
  void syncColorDisplay();
#ifdef HAVE_QT_PDF
  /// Nothing has been drawn or opened on the canvas.
  bool canvasIsEmpty() const;
  /// Give the canvas @p share of the width beside the PDF (0 hides it).
  void setCanvasShare(double share);
  /// Bring a canvas hidden beside the PDF back into view.
  void revealCanvas();
  /// Explain what exporting does to a PDF's text; false means "cancel".
  bool confirmPictureExport();
#endif

  Canvas *_canvas;
  ToolPanel *_toolPanel;
  LayerPanel *_layerPanel;
  ElementBankPanel *_elementBankPanel;
  AutoSaveManager *_autoSaveManager;
  QLabel *_statusLabel;
  QLabel *_measurementLabel;
  QLabel *_documentStatusLabel = nullptr;
  QLabel *_toolStatusLabel = nullptr;
  QLabel *_positionStatusLabel = nullptr;
  QLabel *_zoomStatusLabel = nullptr;
  QAction *_fullScreenAction = nullptr;
  QMenu *_recentFilesMenu;
  QAction *_snapToGridAction;
  QAction *_snapToObjectAction;
  QAction *_autoSaveAction;
  QAction *_rulerAction;
  QAction *_gridAction = nullptr;
  QAction *_exportAnnotatedPdfAction = nullptr;
  QAction *_closePdfAction = nullptr;
  QAction *_filledAction = nullptr;
  QAction *_roundedAction = nullptr;
  QAction *_assistantAction = nullptr;
  QAction *_paletteAction = nullptr;
  QStringList _recentCommands;       ///< used from the palette, latest first
  QLabel *_assistantLabel = nullptr; ///< in the status bar while allowed
  std::unique_ptr<DrawingTools> _assistantTools;
  std::unique_ptr<WindowLink> _assistantLink;
  QAction *_measurementAction;
  bool _documentDirty = false;
  bool _pdfModeTitle = false;
  bool _docksSized = false; ///< initial dock split applied (showEvent)
  /// Set the drawing's dirty state and refresh the window title.
  void setDocumentDirty(bool dirty);
  /// Title shows the document name, a modified marker and the mode.
  void updateWindowTitle();
  void applyHistorySettings();
  bool _pdfDirty = false; ///< PDF annotations not yet exported
  std::unique_ptr<UndoRedoManager> _undoRedoManager;
  ActiveSurface _activeSurface = ActiveSurface::Canvas;

#ifdef HAVE_QT_PDF
  PdfViewer *_pdfViewer;
  PageThumbnailPanel *_thumbnailPanel;
  QSplitter *_centralSplitter;
  QFrame *_pdfPanel;
  QToolBar *_pdfToolBar;
  QLabel *_pdfHeaderLabel;
  QLabel *_pdfPageLabel;
  QSpinBox *_pdfPageSpinBox;
  QComboBox *_pdfZoomCombo;
  QAction *_pdfDarkModeAction = nullptr;
  QAction *_pdfModeAction = nullptr;
  QAction *_thumbnailToggleAction = nullptr;
  bool _pdfPanelOnLeft; // Track if PDF panel is on the left side

  void setupPdfViewer();
  void setupPdfToolBar();
  void showPdfPanel();
  void hidePdfPanel();
  void onPdfPageSpinBoxChanged(int page);
  void onPdfZoomComboChanged(int index);
  void updatePdfZoomCombo(double zoomPercent);
  void onThumbnailPageSelected(int pageIndex);
#endif

  void setupConnections();
  void setupStatusBar();
  void setupLayerPanel();
  void setupMenuBar();
  void setupAutoSave();
  void setupSideTabBars();
  void saveWindowLayout();
  void restoreWindowLayout();
  void updateRecentFilesMenu();
  void applyTheme();
  void performUndo();
  void performRedo();

  SideTabBar *_leftSideTabBar;
};

#endif // MAIN_WINDOW_H
