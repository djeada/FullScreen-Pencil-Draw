#ifndef TOOLPANEL_H
#define TOOLPANEL_H

#include <QAction>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QSlider>
#include <QToolButton>

#include "../core/brush_tip.h"

class BrushPreview;

class ToolPanel : public QDockWidget {
  Q_OBJECT

public:
  explicit ToolPanel(QWidget *parent = nullptr);
  void updateBrushSizeDisplay(int size);
  void updateColorDisplay(const QColor &color);
  void updateZoomDisplay(double zoom);
  void updateOpacityDisplay(int opacity);
  void updateFilledShapesDisplay(bool filled);
  void updateRoundedCornersDisplay(bool rounded);
  void updateGridDisplay(bool visible);
  void setActiveTool(const QString &toolName);
  QString activeTool() const { return activeTool_; }

signals:
  void activeToolChanged(const QString &toolName);
  void shapeSelected(const QString &shapeType);
  void rectangleSelected();
  void diamondSelected();
  void strokeStyleSelected(Qt::PenStyle style);
  void circleSelected();
  void lineSelected();
  void selectionSelected();
  void lassoSelectionSelected();
  void areaSelected();     ///< Select Area (rectangle)
  void freeAreaSelected(); ///< Select Area (freehand)
  void textSizeSelected(int pointSize);
  void fillColorSelected(const QColor &color); ///< invalid: same as line
  void penSelected();
  void highlighterSelected();
  void eraserSelected(); ///< Object Eraser
  void pixelEraserSelected();
  void textSelected();
  void fillSelected();
  void colorSelectSelected();
  void arrowSelected();
  void curvedArrowSelected();
  void wireSelected();
  void panSelected();
  void mermaidSelected();
  void bezierSelected();
  void textOnPathSelected();
  void colorSelected(const QColor &color);
  void opacitySelected(int opacity);
  void increaseBrushSize();
  void decreaseBrushSize();
  void clearCanvas();
  void undoAction();
  void redoAction();
  void saveAction();
  void openAction();
  void newCanvasAction();
  void zoomInAction();
  void zoomOutAction();
  void zoomResetAction();
  void toggleGridAction();
  void toggleFilledShapesAction();
  void toggleRoundedCornersAction();
  void fillStyleSelected(Qt::BrushStyle style);
  void copyAction();
  void cutAction();
  void pasteAction();
  void duplicateAction();
  void deleteAction();
  void selectAllAction();
  void pressureSensitivityToggled();
  void brushTipSelected(const BrushTip &tip);

private:
  QAction *actionRectangle;
  QAction *actionDiamond;
  QAction *actionCircle;
  QAction *actionLine;
  QAction *actionSelection;
  QAction *actionLassoSelection;
  QAction *actionArea;
  QAction *actionFreeArea;
  QAction *actionPen;
  QAction *actionHighlighter;
  QAction *actionEraser; ///< Object Eraser
  QAction *actionPixelEraser;
  QAction *actionText;
  QAction *actionMermaid;
  QAction *actionFill;
  QAction *actionColorSelect;
  QAction *actionArrow;
  QAction *actionCurvedArrow;
  QAction *actionWire;
  QAction *actionPan;
  QAction *actionBezier;
  QAction *actionTextOnPath;
  QAction *actionIncreaseBrush;
  QAction *actionDecreaseBrush;
  QAction *actionClear;
  QAction *actionUndo;
  QAction *actionRedo;
  QAction *actionSave;
  QAction *actionOpen;
  QAction *actionNew;
  QAction *actionZoomIn;
  QAction *actionZoomOut;
  QAction *actionZoomReset;
  QAction *actionGrid;
  QAction *actionFilledShapes;
  QAction *actionRoundedCorners = nullptr;

public:
  /// The drawing tools, for the command palette.
  QList<QAction *> toolActions() const {
    return {actionSelection, actionLassoSelection,
            actionArea,      actionFreeArea,
            actionPen,       actionHighlighter,
            actionEraser,    actionPixelEraser,
            actionText,      actionMermaid,
            actionRectangle, actionDiamond,
            actionCircle,    actionLine,
            actionArrow,     actionCurvedArrow,
            actionBezier,    actionTextOnPath,
            actionFill,      actionColorSelect,
            actionWire,      actionPan};
  }

private:
  QLabel *brushSizeLabel;
  QLabel *colorPreview;
  QLabel *zoomLabel;
  QLabel *opacityLabel;
  QLabel *brushTipTextLabel_;
  QLabel *fillStyleTextLabel_;
  QSlider *opacitySlider;
  BrushPreview *brushPreview_;
  QCheckBox *pressureSensitivityCheckBox_;
  QComboBox *fillStyleCombo_;
  QComboBox *strokeStyleCombo_ = nullptr;
  QComboBox *brushTipCombo_;
  QColor currentColor_;
  QString activeTool_ = QStringLiteral("Pen");

  void applyTheme();
  void clearActiveToolStyles();
  bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
  void onActionIncreaseBrush();
  void onActionDecreaseBrush();
  void onActionClear();
  void onActionUndo();
  void onActionRedo();
  void onActionSave();
  void onActionOpen();
  void onActionNew();
  void onActionZoomIn();
  void onActionZoomOut();
  void onActionZoomReset();
  void onActionGrid();
  void onActionFilledShapes();
  void onBrushTipChanged(int index);
  void onOpacityChanged(int value);

public slots:
  void onActionColor();
  void onActionRectangle();
  void onActionDiamond();
  void onActionCircle();
  void onActionLine();
  void onActionSelection();
  void onActionLassoSelection();
  void onActionArea();
  void onActionFreeArea();
  void onActionPen();
  void onActionHighlighter();
  void onActionEraser();
  void onActionPixelEraser();
  void onActionText();
  void onActionMermaid();
  void onActionFill();
  void onActionColorSelect();
  void onActionArrow();
  void onActionCurvedArrow();
  void onActionWire();
  void onActionPan();
  void onActionBezier();
  void onActionTextOnPath();
};

#endif // TOOLPANEL_H
