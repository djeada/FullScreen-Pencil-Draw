/**
 * @file test_canvas_interaction.cpp
 * @brief Interaction tests for Canvas selection and dragging.
 */
#include "../src/core/app_constants.h"
#include "../src/core/auto_save_manager.h"
#include "../src/core/document_exporter.h"
#include "../src/core/fill_utils.h"
#include "../src/core/item_store.h"
#include "../src/core/layer.h"
#include "../src/core/project_serializer.h"
#include "../src/core/raster_surface.h"
#include "../src/core/recent_files_manager.h"
#include "../src/core/recovery_store.h"
#include "../src/core/theme_manager.h"
#include "../src/widgets/brush_stroke_item.h"
#include "../src/widgets/canvas.h"
#include "../src/widgets/electronics_elements.h"
#include "../src/widgets/element_factory.h"
#include "../src/widgets/latex_text_item.h"
#include "../src/widgets/layer_panel.h"
#ifdef HAVE_QT_PDF
#include "../src/tools/tool_manager.h"
#include "../src/widgets/pdf_viewer.h"
#include <QPdfWriter>
#endif
#include "../src/widgets/raster_layer_item.h"
#include "../src/widgets/resize_canvas_dialog.h"
#include "../src/widgets/text_on_path_item.h"
#include "../src/widgets/tool_panel.h"
#include "../src/widgets/transform_handle_item.h"
#include "../src/widgets/wire_item.h"
#include "../src/windows/main_window.h"
#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QFile>
#include <QGraphicsEllipseItem>
#include <QGraphicsItemGroup>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsProxyWidget>
#include <QGraphicsRectItem>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSet>
#include <QSignalSpy>
#include <QSlider>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>

namespace {
template <typename T> int countItems(QGraphicsScene *scene) {
  int count = 0;
  if (!scene)
    return count;
  for (QGraphicsItem *item : scene->items()) {
    if (dynamic_cast<T *>(item))
      ++count;
  }
  return count;
}

// Visible-only variant: the canvas keeps a permanently hidden eraser-preview
// ellipse in the scene, which must not be mistaken for a leaked marker.
template <typename T> int countVisibleItems(QGraphicsScene *scene) {
  int count = 0;
  if (!scene)
    return count;
  for (QGraphicsItem *item : scene->items()) {
    if (dynamic_cast<T *>(item) && item->isVisible())
      ++count;
  }
  return count;
}

template <typename T> T *findItem(QGraphicsScene *scene) {
  if (!scene)
    return nullptr;
  for (QGraphicsItem *item : scene->items()) {
    if (auto *typed = dynamic_cast<T *>(item))
      return typed;
  }
  return nullptr;
}

TransformHandleItem *findTransformHandle(QGraphicsScene *scene) {
  if (!scene)
    return nullptr;
  for (QGraphicsItem *item : scene->items()) {
    if (item && item->type() == TransformHandleItem::Type)
      return static_cast<TransformHandleItem *>(item);
  }
  return nullptr;
}

bool hasTransformHandle(QGraphicsScene *scene) {
  if (!scene)
    return false;
  for (QGraphicsItem *item : scene->items()) {
    if (item && item->type() == TransformHandleItem::Type)
      return true;
  }
  return false;
}
// Press, move (with the button held) and release in scene coordinates.
void dragScene(Canvas &canvas, const QPointF &from, const QPointF &to,
               int steps = 10) {
  const QPoint a = canvas.mapFromScene(from);
  const QPoint b = canvas.mapFromScene(to);
  QTest::mousePress(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, a);
  for (int i = 1; i <= steps; ++i) {
    const QPoint p = a + (b - a) * i / steps;
    QMouseEvent move(QEvent::MouseMove, QPointF(p),
                     QPointF(canvas.viewport()->mapToGlobal(p)), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &move);
  }
  QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, b);
  QApplication::processEvents();
}

// Move with the left button held (QTest::mouseMove cannot say so).
void holdMove(Canvas &canvas, const QPointF &to,
              Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  const QPoint p = canvas.mapFromScene(to);
  QMouseEvent move(QEvent::MouseMove, QPointF(p),
                   QPointF(canvas.viewport()->mapToGlobal(p)), Qt::NoButton,
                   Qt::LeftButton, modifiers);
  QApplication::sendEvent(canvas.viewport(), &move);
}

void press(Canvas &canvas, const QPointF &at,
           Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QTest::mousePress(canvas.viewport(), Qt::LeftButton, modifiers,
                    canvas.mapFromScene(at));
}

void release(Canvas &canvas, const QPointF &at,
             Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, modifiers,
                      canvas.mapFromScene(at));
}

QGraphicsRectItem *addBox(Canvas &canvas, const QPointF &at) {
  auto *rect = new QGraphicsRectItem(0, 0, 80, 80);
  rect->setBrush(Qt::blue);
  rect->setPos(at);
  rect->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
  canvas.registerItem(rect);
  return rect;
}

QGraphicsPixmapItem *addOpaqueImage(Canvas &canvas, const QRectF &rect,
                                    const QColor &color = Qt::red) {
  QImage image(rect.size().toSize(), QImage::Format_ARGB32_Premultiplied);
  image.fill(color);
  auto *item = new QGraphicsPixmapItem(QPixmap::fromImage(image));
  item->setPos(rect.topLeft());
  canvas.registerItem(item);
  return item;
}

int alphaAt(QGraphicsPixmapItem *item, const QPointF &scenePos) {
  const QPointF local = item->mapFromScene(scenePos) - item->offset();
  return qAlpha(item->pixmap().toImage().pixel(local.toPoint()));
}

bool inScene(Canvas &canvas, QGraphicsItem *item) {
  return canvas.scene()->items().contains(item);
}

void showCanvas(Canvas &canvas) {
  canvas.resize(900, 700);
  canvas.show();
  QVERIFY(QTest::qWaitForWindowExposed(&canvas));
  canvas.scene()->setSceneRect(0, 0, 800, 600);
  canvas.centerOn(400, 300);
}

// Answer the next modal message box with @p button once it is open.
void answerNextMessageBox(QMessageBox::StandardButton button) {
  QTimer::singleShot(0, [button]() {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!box) {
      answerNextMessageBox(button); // not open yet: try again
      return;
    }
    if (QAbstractButton *b = box->button(button))
      b->click();
  });
}
} // namespace

class TestCanvasInteraction : public QObject {
  Q_OBJECT

private slots:
  void resizeCanvasAnchorsDescribeTheirPositions() {
    ResizeCanvasDialog dialog(800, 600);
    QCOMPARE(dialog.getAnchor(), ResizeCanvasDialog::Center);
    auto *grid = dialog.findChild<QGridLayout *>();
    QVERIFY(grid);

    const QStringList names = {"Top left",    "Top center",    "Top right",
                               "Middle left", "Center",        "Middle right",
                               "Bottom left", "Bottom center", "Bottom right"};
    QSet<QString> tips;
    QList<QPushButton *> buttons;
    for (int i = 0; i < names.size(); ++i) {
      auto *cell = grid->itemAtPosition(i / 3, i % 3);
      QVERIFY(cell);
      auto *button = qobject_cast<QPushButton *>(cell->widget());
      QVERIFY(button);
      QCOMPARE(button->accessibleName(), names[i]);
      QVERIFY(!button->toolTip().isEmpty());
      tips.insert(button->toolTip());
      QCOMPARE(button->isChecked(), i == ResizeCanvasDialog::Center);
      buttons.append(button);
    }
    QCOMPARE(tips.size(), names.size());

    QTest::keyClick(buttons.last(), Qt::Key_Space);
    QCOMPARE(dialog.getAnchor(), ResizeCanvasDialog::BottomRight);
    for (auto *button : buttons)
      QCOMPARE(button->isChecked(), button == buttons.last());
  }

  // Bounding-box resize works along the scene axes even for a rotated item.
  void resizeOfRotatedItemFollowsSceneAxes() {
    QGraphicsScene scene;
    auto *rect = new QGraphicsRectItem(0, 0, 100, 20);
    rect->setPos(200, 200);
    QTransform rotate;
    rotate.translate(50, 10);
    rotate.rotate(90);
    rotate.translate(-50, -10);
    rect->setTransform(rotate);
    scene.addItem(rect);
    const QRectF before = rect->sceneBoundingRect();
    const QPointF anchor = before.topLeft();

    TransformHandleItem::scaleInScene(rect, 2.0, 1.0, anchor);

    const QRectF after = rect->sceneBoundingRect();
    QVERIFY(qAbs(after.width() - before.width() * 2.0) < 0.5);
    QVERIFY(qAbs(after.height() - before.height()) < 0.5);
    QVERIFY(qAbs(after.left() - before.left()) < 0.5);
    QVERIFY(qAbs(after.top() - before.top()) < 0.5);
  }

  void initTestCase() {
    // Keep settings and recovery snapshots away from the user's real ones
    // (a leftover recovery copy would otherwise open a modal prompt when a
    // test creates a MainWindow).
    QStandardPaths::setTestModeEnabled(true);
  }

  void selectionClickSelectsItemAndShowsHandles() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    auto *rect = new QGraphicsRectItem(QRectF(0, 0, 120, 80));
    rect->setFlag(QGraphicsItem::ItemIsSelectable, true);
    rect->setFlag(QGraphicsItem::ItemIsMovable, true);
    rect->setPos(180, 140);
    canvas.scene()->addItem(rect);

    canvas.setShape("Selection");
    QApplication::processEvents();

    const QPoint viewPos =
        canvas.mapFromScene(rect->sceneBoundingRect().center());
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      viewPos);

    QVERIFY(rect->isSelected());
    QVERIFY(hasTransformHandle(canvas.scene()));
  }

  void selectionDragMovesItem() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    auto *rect = new QGraphicsRectItem(QRectF(0, 0, 120, 80));
    rect->setFlag(QGraphicsItem::ItemIsSelectable, true);
    rect->setFlag(QGraphicsItem::ItemIsMovable, true);
    rect->setPos(220, 180);
    canvas.scene()->addItem(rect);

    canvas.setShape("Selection");
    QApplication::processEvents();

    const QPoint startPos =
        canvas.mapFromScene(rect->sceneBoundingRect().center());
    const QPoint endPos = startPos + QPoint(36, 24);
    const QPointF oldPos = rect->pos();

    QTest::mousePress(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      startPos);
    QTest::mouseMove(canvas.viewport(), endPos, 20);
    QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                        endPos);

    QVERIFY(rect->isSelected());
    QVERIFY(QLineF(oldPos, rect->pos()).length() > 1.0);
  }

  void mainWindowSelectionModeStillSelectsAndDrags() {
    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *canvas = window.findChild<Canvas *>();
    QVERIFY(canvas);

    canvas->setShape("Selection");
    QApplication::processEvents();

    auto *rect = new QGraphicsRectItem(QRectF(0, 0, 120, 80));
    rect->setFlag(QGraphicsItem::ItemIsSelectable, true);
    rect->setFlag(QGraphicsItem::ItemIsMovable, true);
    rect->setPos(260, 210);
    canvas->scene()->addItem(rect);

    const QPoint startPos =
        canvas->mapFromScene(rect->sceneBoundingRect().center());
    const QPoint endPos = startPos + QPoint(28, 18);
    const QPointF oldPos = rect->pos();

    QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier,
                      startPos);
    QVERIFY(rect->isSelected());

    QTest::mousePress(canvas->viewport(), Qt::LeftButton, Qt::NoModifier,
                      startPos);
    QTest::mouseMove(canvas->viewport(), endPos, 20);
    QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier,
                        endPos);

    QVERIFY(rect->isSelected());
    QVERIFY(QLineF(oldPos, rect->pos()).length() > 1.0);
  }

  // --- Bezier tool on the canvas -----------------------------------------

  void bezierToolCommitsPathOnDoubleClick() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setBezierTool();
    QApplication::processEvents();

    const QPoint a(150, 150);
    const QPoint b(300, 220);
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, a);
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, b);
    QTest::mouseDClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, b);
    QApplication::processEvents();

    auto *path = findItem<QGraphicsPathItem>(canvas.scene());
    QVERIFY2(path, "double-click should commit the bezier path");
    QVERIFY(path->path().elementCount() >= 2);
    // Anchor markers are preview-only and must not survive finalization.
    QCOMPARE(countVisibleItems<QGraphicsEllipseItem>(canvas.scene()), 0);
  }

  void bezierToolEscapeDiscardsPath() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setBezierTool();
    QApplication::processEvents();

    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(160, 160));
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(280, 240));
    QApplication::processEvents();

    QVERIFY(canvas.cancelActiveGesture());
    QApplication::processEvents();

    QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 0);
    QCOMPARE(countVisibleItems<QGraphicsEllipseItem>(canvas.scene()), 0);
  }

  void bezierToolSwitchingToolLeavesNoPreviewItems() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setBezierTool();
    QApplication::processEvents();

    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(170, 170));
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(290, 250));
    QApplication::processEvents();

    // Switching tools finalizes the path; the markers must be cleaned up.
    canvas.setPenTool();
    QApplication::processEvents();

    QCOMPARE(countVisibleItems<QGraphicsEllipseItem>(canvas.scene()), 0);
  }

  void loadingADocumentMidGestureDropsPreviewItems() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString projectPath = dir.filePath("doc.fspd");

    // A minimal saved document to load over the in-progress gesture.
    {
      Canvas source;
      auto *rect = new QGraphicsRectItem(QRectF(0, 0, 40, 40));
      source.scene()->addItem(rect);
      QVERIFY(ProjectSerializer::saveProject(
          projectPath, source.scene(), source.itemStore(),
          source.layerManager(), source.scene()->sceneRect(), Qt::white));
    }

    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setBezierTool();
    QApplication::processEvents();
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(180, 180));
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(300, 260));
    QApplication::processEvents();
    QCOMPARE(countVisibleItems<QGraphicsEllipseItem>(canvas.scene()), 2);

    // Replacing the document must not leave the tool holding pointers to
    // items the load is about to delete.
    canvas.openRecentFile(projectPath);
    QApplication::processEvents();

    QCOMPARE(countVisibleItems<QGraphicsEllipseItem>(canvas.scene()), 0);

    // The tool must be usable again afterwards, without touching stale state.
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(200, 200));
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(320, 280));
    QTest::mouseDClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                       QPoint(320, 280));
    QApplication::processEvents();
    QVERIFY(findItem<QGraphicsPathItem>(canvas.scene()));
  }

  // --- Inline text editing ------------------------------------------------

  void escapeCancelRemovesEmptyTextItem() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setTextTool();
    QApplication::processEvents();

    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(240, 200));
    QApplication::processEvents();

    auto *textItem = findItem<LatexTextItem>(canvas.scene());
    QVERIFY2(textItem, "clicking with the text tool should create an item");
    QVERIFY(textItem->isEditing());

    auto *proxy = findItem<QGraphicsProxyWidget>(canvas.scene());
    QVERIFY(proxy && proxy->widget());
    QTest::keyClick(proxy->widget(), Qt::Key_Escape);

    QApplication::processEvents();
    QTest::qWait(50);
    QApplication::processEvents();

    QCOMPARE(countItems<LatexTextItem>(canvas.scene()), 0);
  }

  // --- Transform handles --------------------------------------------------

  void transformHandlesShrinkInSceneUnitsWhenZoomingIn() {
    Canvas canvas;
    canvas.resize(800, 600);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    auto *rect = new QGraphicsRectItem(QRectF(0, 0, 120, 80));
    rect->setFlag(QGraphicsItem::ItemIsSelectable, true);
    rect->setFlag(QGraphicsItem::ItemIsMovable, true);
    rect->setPos(200, 160);
    canvas.scene()->addItem(rect);

    canvas.setShape("Selection");
    QApplication::processEvents();

    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(rect->sceneBoundingRect().center()));
    QApplication::processEvents();

    TransformHandleItem *handle = findTransformHandle(canvas.scene());
    QVERIFY(handle);
    const QRectF before = handle->boundingRect();

    canvas.zoomIn();
    canvas.zoomIn();
    QApplication::processEvents();

    // Handles keep a constant on-screen size, so their scene-space footprint
    // must shrink as the view scales up.
    const QRectF after = handle->boundingRect();
    QVERIFY2(after.width() < before.width(),
             "handle bounds should shrink in scene units after zooming in");
    QVERIFY(after.height() < before.height());
  }

  // --- Layer panel --------------------------------------------------------

  void layerPanelContentStaysReachableWhenTheWindowIsShort() {
    MainWindow window;
    window.resize(1000, 400); // too short for the full layer panel content
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *layerPanel = window.findChild<LayerPanel *>();
    QVERIFY(layerPanel);
    auto *scrollArea = layerPanel->findChild<QScrollArea *>();
    QVERIFY2(scrollArea, "layer panel contents must live in a scroll area");
    QVERIFY(scrollArea->widgetResizable());
    QVERIFY(scrollArea->widget());

    QApplication::processEvents();
    QTest::qWait(50);
    QApplication::processEvents();

    // The controls below the tree (opacity, blend mode, buttons) are taller
    // than the dock here, so they must be reachable by scrolling.
    QVERIFY2(scrollArea->widget()->sizeHint().height() > 0,
             "scrolled contents should report a size hint");
    QVERIFY2(scrollArea->verticalScrollBarPolicy() != Qt::ScrollBarAlwaysOff,
             "vertical scrolling must not be disabled");
  }

  // --- Fill ---------------------------------------------------------------

  void fillRecolorsPressureStrokeBrush() {
    QGraphicsScene scene;

    // Pressure strokes are filled outlines drawn with Qt::NoPen.
    QPainterPath outline;
    outline.addRect(QRectF(0, 0, 100, 60));
    auto *stroke = new QGraphicsPathItem(outline);
    stroke->setPen(Qt::NoPen);
    stroke->setBrush(QBrush(Qt::red));
    scene.addItem(stroke);

    const bool filled =
        fillTopItemAtPoint(&scene, QPointF(50, 30), QBrush(Qt::blue), nullptr,
                           nullptr, nullptr, [](std::unique_ptr<Action>) {});

    QVERIFY(filled);
    QCOMPARE(stroke->brush().color(), QColor(Qt::blue));
    // The invisible pen must stay invisible.
    QCOMPARE(stroke->pen().style(), Qt::NoPen);
  }

  void fillRecolorsStrokedPathPen() {
    QGraphicsScene scene;

    QPainterPath line;
    line.moveTo(0, 0);
    line.lineTo(100, 0);
    auto *stroked = new QGraphicsPathItem(line);
    stroked->setPen(QPen(Qt::red, 8));
    stroked->setBrush(Qt::NoBrush);
    scene.addItem(stroked);

    const bool filled =
        fillTopItemAtPoint(&scene, QPointF(50, 0), QBrush(Qt::blue), nullptr,
                           nullptr, nullptr, [](std::unique_ptr<Action>) {});

    QVERIFY(filled);
    QCOMPARE(stroked->pen().color(), QColor(Qt::blue));
  }

  // ---- Object Eraser vs Pixel Eraser (#167) ----

  void objectEraserRemovesOnlyTheTouchedObjectAndUndoRestoresIt() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = new QGraphicsRectItem(0, 0, 60, 60);
    a->setBrush(Qt::blue);
    a->setPos(100, 100);
    auto *b = new QGraphicsRectItem(0, 0, 60, 60);
    b->setBrush(Qt::green);
    b->setPos(200, 100);
    auto *c = new QGraphicsRectItem(0, 0, 60, 60);
    c->setPos(300, 100);
    canvas.registerItem(a);
    canvas.registerItem(b);
    canvas.registerItem(c);
    Layer *layer = canvas.layerManager()->activeLayer();
    const QList<ItemId> order = layer->itemIds();

    canvas.setEraserTool();
    QVERIFY(canvas.isObjectEraserActive());
    // One drag across b's interior (and nothing else).
    dragScene(canvas, QPointF(215, 130), QPointF(245, 130));
    QVERIFY(!inScene(canvas, b));
    QVERIFY(inScene(canvas, a));
    QVERIFY(inScene(canvas, c));

    // The sweep is one undo step, restoring b with its layer and order.
    canvas.undoLastAction();
    QVERIFY(inScene(canvas, b));
    QCOMPARE(canvas.layerManager()->findLayerForItem(b), layer);
    QCOMPARE(layer->itemIds(), order);
  }

  void objectEraserSkipsLockedAndHiddenLayers() {
    Canvas canvas;
    showCanvas(canvas);
    LayerManager *layers = canvas.layerManager();
    Layer *locked = layers->createLayer("Locked");
    layers->setActiveLayer(1);
    auto *onLocked = new QGraphicsRectItem(0, 0, 80, 80);
    onLocked->setBrush(Qt::black);
    onLocked->setPos(100, 100);
    canvas.registerItem(onLocked);
    locked->setLocked(true);

    Layer *hidden = layers->createLayer("Hidden");
    layers->setActiveLayer(2);
    auto *onHidden = new QGraphicsRectItem(0, 0, 80, 80);
    onHidden->setBrush(Qt::black);
    onHidden->setPos(100, 100);
    canvas.registerItem(onHidden);
    hidden->setVisible(false);

    canvas.setEraserTool();
    dragScene(canvas, QPointF(110, 140), QPointF(170, 140));
    QVERIFY(inScene(canvas, onLocked));
    QVERIFY(inScene(canvas, onHidden));
  }

  void objectEraserNeedsVisiblePixelsOfAnImage() {
    Canvas canvas;
    showCanvas(canvas);
    QImage image(200, 200, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
      QPainter p(&image);
      p.fillRect(QRect(0, 0, 20, 20), Qt::black);
    }
    auto *item = new QGraphicsPixmapItem(QPixmap::fromImage(image));
    item->setPos(100, 100);
    canvas.registerItem(item);
    canvas.setEraserTool();
    // Inside the bounding box but over transparent pixels only.
    dragScene(canvas, QPointF(180, 200), QPointF(220, 200));
    QVERIFY(inScene(canvas, item));
    // Over the visible corner.
    dragScene(canvas, QPointF(105, 110), QPointF(115, 110));
    QVERIFY(!inScene(canvas, item));
  }

  void pixelEraserMakesPartialTransparencyAndIsOneUndoStep() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsPixmapItem *image =
        addOpaqueImage(canvas, QRectF(100, 100, 200, 200));
    auto *vector = new QGraphicsRectItem(0, 0, 200, 40);
    vector->setBrush(Qt::blue);
    vector->setPos(100, 180);
    canvas.registerItem(vector);

    canvas.setPixelEraserTool();
    QVERIFY(canvas.isPixelEraserActive());
    QVERIFY(!canvas.isObjectEraserActive());
    dragScene(canvas, QPointF(140, 200), QPointF(260, 200));

    // The image keeps existing; only the touched pixels became transparent.
    QVERIFY(inScene(canvas, image));
    QVERIFY(inScene(canvas, vector)); // vector objects are never touched
    QCOMPARE(alphaAt(image, QPointF(200, 200)), 0);
    QCOMPARE(alphaAt(image, QPointF(200, 120)), 255);

    canvas.undoLastAction();
    QCOMPARE(alphaAt(image, QPointF(200, 200)), 255);
    canvas.redoLastAction();
    QCOMPARE(alphaAt(image, QPointF(200, 200)), 0);
  }

  void pixelEraserRespectsTheColourSelection() {
    Canvas canvas;
    showCanvas(canvas);
    QImage image(200, 100, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::red);
    {
      QPainter p(&image);
      p.fillRect(QRect(100, 0, 100, 100), Qt::blue);
    }
    auto *item = new QGraphicsPixmapItem(QPixmap::fromImage(image));
    item->setPos(100, 100);
    canvas.registerItem(item);
    // Select the red half by colour, then erase across both halves.
    canvas.setShape("ColorSelect");
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(120, 150)));
    QVERIFY(canvas.hasActiveColorSelection());
    canvas.setPixelEraserTool();
    // Let the double-click interval pass so the next press is a press.
    QTest::qWait(QApplication::doubleClickInterval() + 50);
    dragScene(canvas, QPointF(130, 150), QPointF(270, 150));
    QCOMPARE(alphaAt(item, QPointF(150, 150)), 0);   // selected: erased
    QCOMPARE(alphaAt(item, QPointF(250, 150)), 255); // unselected: kept
  }

  void pixelEraserLeavesVectorOnlyLayersAloneAndSaysWhy() {
    Canvas canvas;
    showCanvas(canvas);
    auto *vector = new QGraphicsRectItem(0, 0, 100, 100);
    vector->setBrush(Qt::blue);
    vector->setPos(100, 100);
    canvas.registerItem(vector);
    QSignalSpy hint(&canvas, &Canvas::statusMessage);
    canvas.setPixelEraserTool();
    dragScene(canvas, QPointF(120, 150), QPointF(180, 150));
    QVERIFY(inScene(canvas, vector));
    QCOMPARE(hint.count(), 1);
  }

  void rasterLayerPaintAndEraseSurviveSaveAndReopen() {
    QTemporaryDir dir;
    const QString path = dir.filePath("hybrid.fspd");
    {
      Canvas canvas;
      showCanvas(canvas);
      auto *vector = new QGraphicsRectItem(0, 0, 50, 50);
      vector->setPos(500, 100);
      canvas.registerItem(vector);
      LayerManager *layers = canvas.layerManager();
      layers->createLayer("Paint", Layer::Type::Raster);
      layers->setActiveLayer(1);

      canvas.setPenTool();
      dragScene(canvas, QPointF(100, 300), QPointF(400, 300));
      RasterLayerItem *raster = findItem<RasterLayerItem>(canvas.scene());
      QVERIFY(raster);
      QCOMPARE(qAlpha(raster->surface().pixel(QPoint(250, 300))), 255);
      QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 0);

      canvas.setPixelEraserTool();
      dragScene(canvas, QPointF(240, 290), QPointF(260, 310), 4);
      QCOMPARE(qAlpha(raster->surface().pixel(QPoint(250, 300))), 0);
      QCOMPARE(qAlpha(raster->surface().pixel(QPoint(120, 300))), 255);
      QVERIFY(inScene(canvas, raster)); // the layer content stays

      // Object Eraser never deletes raster layer content.
      canvas.setEraserTool();
      dragScene(canvas, QPointF(110, 300), QPointF(130, 300));
      QVERIFY(inScene(canvas, raster));

      // Undo the pixel erase, redo it: one step each.
      canvas.undoLastAction();
      QCOMPARE(qAlpha(raster->surface().pixel(QPoint(250, 300))), 255);
      canvas.redoLastAction();
      QCOMPARE(qAlpha(raster->surface().pixel(QPoint(250, 300))), 0);

      QSignalSpy saved(&canvas, &Canvas::documentSaved);
      QVERIFY(canvas.saveProjectTo(path, /*interactive=*/false));
      QCOMPARE(saved.count(), 1);
      QCOMPARE(canvas.currentFilePath(), path);
    }
    Canvas reopened;
    QSignalSpy loaded(&reopened, &Canvas::documentLoaded);
    QVERIFY(reopened.loadProjectFile(path, false));
    QCOMPARE(loaded.count(), 1);
    QCOMPARE(reopened.layerManager()->layer(1)->type(), Layer::Type::Raster);
    RasterLayerItem *raster = findItem<RasterLayerItem>(reopened.scene());
    QVERIFY(raster);
    QCOMPARE(qAlpha(raster->surface().pixel(QPoint(250, 300))), 0);
    QCOMPARE(qAlpha(raster->surface().pixel(QPoint(120, 300))), 255);
    QCOMPARE(countItems<QGraphicsRectItem>(reopened.scene()), 1);
  }

  void recoveredDocumentsOpenAsUnsavedWithoutAFileName() {
    QTemporaryDir dir;
    const QString path = dir.filePath("snapshot.fspd");
    {
      Canvas source;
      source.registerItem(new QGraphicsRectItem(0, 0, 10, 10));
      QVERIFY(source.saveProjectTo(path, false));
    }
    Canvas canvas;
    QSignalSpy recovered(&canvas, &Canvas::documentRecovered);
    QSignalSpy loaded(&canvas, &Canvas::documentLoaded);
    QVERIFY(canvas.loadProjectFile(path, false, /*recovered=*/true));
    QCOMPARE(recovered.count(), 1);
    QCOMPARE(loaded.count(), 0);
    // Saving must ask where instead of overwriting the snapshot/original.
    QVERIFY(canvas.currentFilePath().isEmpty());
  }

  void failedSaveKeepsTheDocumentModified() {
    Canvas canvas;
    canvas.registerItem(new QGraphicsRectItem(0, 0, 10, 10));
    QSignalSpy saved(&canvas, &Canvas::documentSaved);
    QSignalSpy failed(&canvas, &Canvas::saveFailed);
    QVERIFY(!canvas.saveProjectTo("/nonexistent-dir-for-fspd/x.fspd", false));
    QCOMPARE(saved.count(), 0);
    QCOMPARE(failed.count(), 1);
    QVERIFY(canvas.currentFilePath().isEmpty());
  }

  // ---- Autosave / recovery lifecycle (#165) ----

  void autosaveRecoversAnEditableDocumentAfterACrash() {
    QTemporaryDir recoveryDir;
    QString crashedSession;
    {
      Canvas canvas;
      auto *rect = new QGraphicsRectItem(0, 0, 40, 40);
      canvas.registerItem(rect);
      canvas.layerManager()->createLayer("Paint", Layer::Type::Raster);
      AutoSaveManager autosave(&canvas, nullptr, recoveryDir.path());
      autosave.setShouldSaveCheck([] { return true; });
      QVERIFY(autosave.performAutoSave());
      QVERIFY(autosave.hasAutoSave());
      crashedSession = autosave.documentId();
      // Another document session never overwrites this one's snapshot.
      Canvas other;
      AutoSaveManager otherAutosave(&other, nullptr, recoveryDir.path());
      otherAutosave.setShouldSaveCheck([] { return true; });
      QVERIFY(otherAutosave.performAutoSave());
      QVERIFY(otherAutosave.autoSavePath() != autosave.autoSavePath());
      otherAutosave.clearAutoSave(); // this one closes cleanly
      QVERIFY(!otherAutosave.hasAutoSave());
    } // the first "crashes": its snapshot stays on disk

    // Next launch.
    Canvas canvas;
    AutoSaveManager autosave(&canvas, nullptr, recoveryDir.path());
    const QList<RecoverySnapshot> found = autosave.recoverableSnapshots();
    QCOMPARE(found.size(), 1);
    QCOMPARE(found.first().documentId, crashedSession);
    QCOMPARE(found.first().layerCount, 2);
    QVERIFY(autosave.recoverSnapshot(found.first()));
    QCOMPARE(canvas.layerManager()->layerCount(), 2);
    QCOMPARE(canvas.layerManager()->layer(1)->type(), Layer::Type::Raster);
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 1);
    // Recovered work is unsaved: no file name, and its snapshot is kept and
    // continued until the user saves or discards.
    QVERIFY(canvas.currentFilePath().isEmpty());
    QCOMPARE(autosave.documentId(), crashedSession);
    QVERIFY(autosave.hasAutoSave());
    // A clean close (after saving) removes it.
    autosave.clearAutoSave();
    QVERIFY(autosave.recoverableSnapshots().isEmpty());
  }
  // ---- Regression tests for glitches found in review ----

  void copyPasteKeepsDiagramElementsAndTheirWireFlags() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsItem *resistor = createDiagramElement("resistor");
    QVERIFY(resistor);
    resistor->setPos(150, 150);
    canvas.registerItem(resistor);
    resistor->setSelected(true);
    canvas.copySelectedItems();
    canvas.pasteItems();
    QCOMPARE(countItems<ResistorElement>(canvas.scene()), 2);
    for (QGraphicsItem *item : canvas.scene()->items())
      if (dynamic_cast<ResistorElement *>(item))
        QVERIFY(item->flags() & QGraphicsItem::ItemSendsGeometryChanges);
    canvas.undoLastAction();
    QCOMPARE(countItems<ResistorElement>(canvas.scene()), 1);
  }

  void drawingOnAHiddenOrLockedLayerIsRefused() {
    Canvas canvas;
    showCanvas(canvas);
    Layer *layer = canvas.layerManager()->activeLayer();
    QSignalSpy message(&canvas, &Canvas::statusMessage);
    layer->setVisible(false);
    canvas.setShape("Rectangle");
    dragScene(canvas, QPointF(100, 100), QPointF(200, 200));
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 0);
    QVERIFY(message.count() >= 1);
    layer->setVisible(true);
    layer->setLocked(true);
    canvas.setPenTool();
    dragScene(canvas, QPointF(100, 100), QPointF(200, 200));
    QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 0);
    layer->setLocked(false);
    dragScene(canvas, QPointF(100, 100), QPointF(200, 200));
    QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 1);
  }

  void deletingALayerBelowKeepsTheSameLayerActive() {
    Canvas canvas;
    LayerManager *layers = canvas.layerManager();
    layers->createLayer("B");
    Layer *c = layers->createLayer("C");
    layers->createLayer("D");
    layers->setActiveLayer(2);
    QCOMPARE(layers->activeLayer(), c);
    QVERIFY(layers->deleteLayer(1));
    QCOMPARE(layers->activeLayer(), c);
    // Merging C down makes the merged result (the layer below) active.
    Layer *below = layers->layer(0);
    QVERIFY(layers->mergeDown(1));
    QCOMPARE(layers->activeLayer(), below);
  }

  void clearCanvasKeepsLockedContentAndIsOneUndoStep() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = new QGraphicsRectItem(0, 0, 20, 20);
    auto *b = new QGraphicsRectItem(0, 0, 20, 20);
    canvas.registerItem(a);
    canvas.registerItem(b);
    Layer *locked = canvas.layerManager()->createLayer("Locked");
    canvas.layerManager()->setActiveLayer(1);
    auto *keep = new QGraphicsRectItem(0, 0, 20, 20);
    canvas.registerItem(keep);
    locked->setLocked(true);
    answerNextMessageBox(QMessageBox::Yes);
    canvas.clearCanvas();
    QVERIFY(!inScene(canvas, a));
    QVERIFY(!inScene(canvas, b));
    QVERIFY(inScene(canvas, keep));
    QCOMPARE(canvas.layerManager()->layerCount(), 2);
    canvas.undoLastAction();
    QVERIFY(inScene(canvas, a));
    QVERIFY(inScene(canvas, b));
  }

  void everyRecordedEditMarksTheWindowModified() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *canvas = window.findChild<Canvas *>();
    QVERIFY(canvas);
    auto *rect = new QGraphicsRectItem(0, 0, 30, 30);
    rect->setFlag(QGraphicsItem::ItemIsSelectable);
    canvas->registerItem(rect);
    QVERIFY(!window.isWindowModified());
    QVERIFY(window.windowTitle().contains(QStringLiteral("Untitled")));
    // Delete emits no canvasModified of its own; the history marks it.
    rect->setSelected(true);
    canvas->deleteSelectedItems();
    QVERIFY(!inScene(*canvas, rect));
    QVERIFY(window.isWindowModified());
  }

  void layerPropertyChangesMarkTheWindowModified() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *canvas = window.findChild<Canvas *>();
    QVERIFY(canvas);
    QVERIFY(!window.isWindowModified());
    LayerManager *layers = canvas->layerManager();
    Layer *layer = layers->activeLayer();
    layer->setName("Renamed");
    layers->notifyLayerChanged(layer);
    QVERIFY(window.isWindowModified());
  }

  void switchingToolsMidDragKeepsTheMoveUndoable() {
    Canvas canvas;
    showCanvas(canvas);
    auto *rect = new QGraphicsRectItem(0, 0, 80, 80);
    rect->setBrush(Qt::blue);
    rect->setPos(200, 200);
    rect->setFlags(QGraphicsItem::ItemIsSelectable |
                   QGraphicsItem::ItemIsMovable);
    canvas.registerItem(rect);
    canvas.setShape("Selection");
    const QPoint start = canvas.mapFromScene(QPointF(240, 240));
    const QPoint end = start + QPoint(60, 40);
    QTest::mousePress(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas.viewport(), end, 20);
    const QPointF moved = rect->pos();
    QVERIFY(QLineF(moved, QPointF(200, 200)).length() > 1.0);
    canvas.setPenTool(); // e.g. "P" pressed while still dragging
    QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, Qt::NoModifier, end);
    canvas.undoLastAction();
    QCOMPARE(rect->pos(), QPointF(200, 200));
  }

  void hardPixelEraserStrengthAppliesOncePerStroke() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsPixmapItem *image =
        addOpaqueImage(canvas, QRectF(100, 100, 300, 100));
    canvas.setPixelEraserTool();
    canvas.setPixelEraserStrength(50);
    canvas.setPixelEraserHardness(100);
    // Many small steps: consecutive capsules overlap at every event.
    dragScene(canvas, QPointF(120, 150), QPointF(380, 150), 40);
    for (int x = 140; x <= 360; x += 7) {
      const int alpha = alphaAt(image, QPointF(x, 150));
      QVERIFY2(
          alpha >= 110 && alpha <= 145,
          qPrintable(QStringLiteral("alpha %1 at x=%2").arg(alpha).arg(x)));
    }
  }

  void translucentRasterStrokesHaveNoBeads() {
    Canvas canvas;
    showCanvas(canvas);
    LayerManager *layers = canvas.layerManager();
    layers->createLayer("Paint", Layer::Type::Raster);
    layers->setActiveLayer(1);
    canvas.setOpacity(128);
    canvas.setPenTool();
    dragScene(canvas, QPointF(120, 300), QPointF(600, 300), 40);
    RasterLayerItem *raster = findItem<RasterLayerItem>(canvas.scene());
    QVERIFY(raster);
    int lo = 255, hi = 0;
    for (int x = 150; x <= 570; x += 3) {
      const int a = qAlpha(raster->surface().pixel(QPoint(x, 300)));
      lo = qMin(lo, a);
      hi = qMax(hi, a);
    }
    QVERIFY2(lo > 0 && hi - lo <= 8,
             qPrintable(QStringLiteral("alpha range %1..%2").arg(lo).arg(hi)));
  }

  void highlighterPaintsPixelsOnARasterLayer() {
    Canvas canvas;
    showCanvas(canvas);
    LayerManager *layers = canvas.layerManager();
    layers->createLayer("Paint", Layer::Type::Raster);
    layers->setActiveLayer(1);
    canvas.setHighlighterTool();
    dragScene(canvas, QPointF(120, 300), QPointF(400, 300));
    RasterLayerItem *raster = findItem<RasterLayerItem>(canvas.scene());
    QVERIFY(raster);
    QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 0);
    const int alpha = qAlpha(raster->surface().pixel(QPoint(250, 300)));
    QVERIFY(alpha > 0 && alpha < 255); // translucent, like on vector layers
  }

  void wiresKeepTheirStackingOrderAndLockAfterReopen() {
    QTemporaryDir dir;
    const QString path = dir.filePath("wires.fspd");
    {
      Canvas canvas;
      auto *a = static_cast<ElectronicsElementItem *>(
          createDiagramElement("resistor"));
      auto *b = static_cast<ElectronicsElementItem *>(
          createDiagramElement("resistor"));
      a->setPos(100, 100);
      b->setPos(300, 100);
      canvas.registerItem(a);
      canvas.registerItem(b);
      auto *wire = new WireItem(a, 0, b, 0);
      canvas.scene()->addItem(wire);
      const ItemId wireId = canvas.registerItem(wire);
      wire->setData(0, "locked");
      Layer *layer = canvas.layerManager()->activeLayer();
      layer->moveItem(layer->indexOfItem(wireId), 0); // bottom of the stack
      QVERIFY(canvas.saveProjectTo(path, false));
    }
    Canvas reopened;
    QVERIFY(reopened.loadProjectFile(path, false));
    WireItem *wire = findItem<WireItem>(reopened.scene());
    QVERIFY(wire);
    Layer *layer = reopened.layerManager()->activeLayer();
    QCOMPARE(layer->indexOfItem(reopened.itemStore()->idForItem(wire)), 0);
    QCOMPARE(wire->data(0).toString(), QStringLiteral("locked"));
  }

  void wiresStayOutOfGroupsAndFollowGroupedElements() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a =
        static_cast<ElectronicsElementItem *>(createDiagramElement("resistor"));
    auto *b =
        static_cast<ElectronicsElementItem *>(createDiagramElement("resistor"));
    a->setPos(100, 100);
    b->setPos(300, 100);
    canvas.registerItem(a);
    canvas.registerItem(b);
    auto *wire = new WireItem(a, 0, b, 0);
    canvas.scene()->addItem(wire);
    canvas.registerItem(wire);
    for (QGraphicsItem *item :
         {static_cast<QGraphicsItem *>(a), static_cast<QGraphicsItem *>(b),
          static_cast<QGraphicsItem *>(wire)})
      item->setSelected(true);
    canvas.groupSelectedItems();
    QVERIFY(a->parentItem());
    QVERIFY(!wire->parentItem()); // wires are never grouped
    // Moving the group moves the pins; the wire must follow them.
    a->parentItem()->moveBy(50, 70);
    const QPointF pin = a->pinScenePos(0);
    QVERIFY(QLineF(wire->path().pointAtPercent(0), pin).length() < 1.0 ||
            QLineF(wire->path().pointAtPercent(1), pin).length() < 1.0);
  }

  void rulerKeepsItsScreenSizeWhenZooming() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.toggleRuler();
    const QColor rulerBackground(50, 50, 50);
    auto isRuler = [&](const QImage &image, int x, int y) {
      const QColor c = image.pixelColor(x, y);
      return qAbs(c.red() - rulerBackground.red()) < 25 &&
             qAbs(c.green() - rulerBackground.green()) < 25 &&
             qAbs(c.blue() - rulerBackground.blue()) < 25;
    };
    for (int zoomSteps : {0, 8}) {
      for (int i = 0; i < zoomSteps; ++i)
        canvas.zoomIn();
      QApplication::processEvents();
      const QImage shot = canvas.viewport()->grab().toImage();
      if (qEnvironmentVariableIsSet("FSPD_SAVE_RULER"))
        shot.save(QStringLiteral("%1/ruler-%2.png")
                      .arg(qEnvironmentVariable("FSPD_SAVE_RULER"))
                      .arg(zoomSteps));
      QVERIFY(isRuler(shot, 60, 3));   // top strip
      QVERIFY(isRuler(shot, 3, 60));   // left strip
      QVERIFY(!isRuler(shot, 60, 60)); // the canvas, at any zoom
    }
  }

  void groupingKeepsItemsAboveLowerLayersAndUngroupKeepsFlags() {
    Canvas canvas;
    showCanvas(canvas);
    LayerManager *layers = canvas.layerManager();
    auto *bottom = new QGraphicsRectItem(0, 0, 400, 400);
    canvas.registerItem(bottom);
    layers->createLayer("Top");
    layers->setActiveLayer(1);
    QGraphicsItem *a = createDiagramElement("resistor");
    QGraphicsItem *b = createDiagramElement("resistor");
    a->setPos(50, 50);
    b->setPos(150, 50);
    canvas.registerItem(a);
    canvas.registerItem(b);
    a->setSelected(true);
    b->setSelected(true);
    canvas.groupSelectedItems();
    QGraphicsItem *group = a->parentItem();
    QVERIFY(group);
    QVERIFY(group->zValue() > bottom->zValue());
    group->setSelected(true);
    canvas.ungroupSelectedItems();
    QVERIFY(!a->parentItem());
    QVERIFY(a->flags() & QGraphicsItem::ItemSendsGeometryChanges);
    QVERIFY(a->zValue() > bottom->zValue());
  }

  void mergeAndFlattenAreUndoableAndKeepHiddenLayers() {
    Canvas canvas;
    showCanvas(canvas);
    LayerManager *layers = canvas.layerManager();
    LayerPanel panel(layers, nullptr);
    panel.setCanvas(&canvas);
    auto *base = new QGraphicsRectItem(0, 0, 10, 10);
    canvas.registerItem(base);
    Layer *locked = layers->createLayer("Locked");
    layers->setActiveLayer(1);
    auto *pinned = new QGraphicsRectItem(0, 0, 10, 10);
    pinned->setFlags(QGraphicsItem::ItemIsSelectable |
                     QGraphicsItem::ItemIsMovable);
    canvas.registerItem(pinned);
    locked->setLocked(true);
    Layer *hidden = layers->createLayer("Hidden");
    layers->setActiveLayer(2);
    auto *secret = new QGraphicsRectItem(0, 0, 10, 10);
    canvas.registerItem(secret);
    hidden->setVisible(false);

    answerNextMessageBox(QMessageBox::Yes);
    QMetaObject::invokeMethod(&panel, "onFlattenAll");
    QCOMPARE(layers->layerCount(), 2); // flattened + the hidden layer
    QVERIFY(!secret->isVisible());     // hidden content stays hidden
    // Items from the locked layer are editable in the unlocked result.
    QVERIFY(pinned->flags() & QGraphicsItem::ItemIsSelectable);

    canvas.undoLastAction();
    QCOMPARE(layers->layerCount(), 3);
    QCOMPARE(layers->findLayerForItem(pinned)->name(),
             QStringLiteral("Locked"));
    QVERIFY(layers->findLayerForItem(pinned)->isLocked());
    QVERIFY(!(pinned->flags() & QGraphicsItem::ItemIsSelectable));
    canvas.redoLastAction();
    QCOMPARE(layers->layerCount(), 2);
  }

  void lockingIsUndoable() {
    Canvas canvas;
    showCanvas(canvas);
    auto *rect = new QGraphicsRectItem(0, 0, 30, 30);
    rect->setFlags(QGraphicsItem::ItemIsSelectable |
                   QGraphicsItem::ItemIsMovable);
    canvas.registerItem(rect);
    rect->setSelected(true);
    canvas.lockSelectedItems();
    QCOMPARE(rect->data(0).toString(), QStringLiteral("locked"));
    QVERIFY(!(rect->flags() & QGraphicsItem::ItemIsMovable));
    canvas.undoLastAction();
    QVERIFY(rect->data(0).toString().isEmpty());
    QVERIFY(rect->flags() & QGraphicsItem::ItemIsMovable);
  }

#ifdef HAVE_QT_PDF
  void pdfTextStillBeingTypedIsCommittedBeforeClosing() {
    QTemporaryDir dir;
    const QString pdfPath = dir.filePath("page.pdf");
    {
      QPdfWriter writer(pdfPath);
      QPainter painter(&writer);
      painter.drawText(100, 100, QStringLiteral("page"));
    }
    PdfViewer viewer;
    viewer.resize(800, 600);
    viewer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&viewer));
    QVERIFY(viewer.openPdf(pdfPath));
    QTRY_VERIFY(viewer.hasPdf());
    viewer.setMode(PdfViewer::Mode::Annotate);
    viewer.setToolType(ToolManager::ToolType::Text);
    QSignalSpy modified(&viewer, &PdfViewer::documentModified);
    QTest::mouseClick(viewer.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(200, 200));
    LatexTextItem *text = findItem<LatexTextItem>(viewer.scene());
    QVERIFY(text);
    QVERIFY(text->isEditing());
    auto *proxy = findItem<QGraphicsProxyWidget>(viewer.scene());
    QVERIFY(proxy && proxy->widget());
    QTest::keyClicks(proxy->widget(), QStringLiteral("hello"));
    QCOMPARE(modified.count(), 0); // not committed yet
    viewer.commitPendingEdits();
    QVERIFY(!text->isEditing());
    QCOMPARE(text->text(), QStringLiteral("hello"));
    QVERIFY(modified.count() >= 1);
  }
#endif

  void escapeKeepsTextTypedIntoANewItem() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setTextTool();
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(240, 200));
    auto *text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text && text->isEditing());
    auto *proxy = findItem<QGraphicsProxyWidget>(canvas.scene());
    QVERIFY(proxy && proxy->widget());
    QTest::keyClicks(proxy->widget(), QStringLiteral("Keep me"));
    QTest::keyClick(proxy->widget(), Qt::Key_Escape);
    QApplication::processEvents();
    text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text);
    QVERIFY(!text->isEditing());
    QCOMPARE(text->text(), QStringLiteral("Keep me"));
  }

#ifdef HAVE_QT_PDF
  void pdfZoomIsRelativeToActualSize() {
    QTemporaryDir dir;
    const QString pdfPath = dir.filePath("page.pdf");
    {
      QPdfWriter writer(pdfPath);
      QPainter painter(&writer);
      painter.drawText(100, 100, QStringLiteral("page"));
    }
    PdfViewer viewer;
    viewer.resize(800, 600);
    viewer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&viewer));
    QSignalSpy zoom(&viewer, &PdfViewer::zoomChanged);
    QVERIFY(viewer.openPdf(pdfPath));
    QTRY_VERIFY(viewer.hasPdf());
    QTRY_VERIFY(zoom.count() >= 1);
    QCOMPARE(qRound(zoom.last().first().toDouble()), 100);
    // At "100%" one PDF inch is one logical screen inch.
    const qreal inchOnScreen = viewer.transform().m11() * viewer.renderDpi();
    QVERIFY(qAbs(inchOnScreen - viewer.logicalDpiX()) < 1.0);
    viewer.setZoomPercent(200);
    QCOMPARE(qRound(viewer.zoomLevel()), 200);
  }
#endif

  void repeatedLibraryClicksDoNotStackElements() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.placeElement(QStringLiteral("resistor"));
    canvas.placeElement(QStringLiteral("resistor"));
    QList<QPointF> positions;
    for (QGraphicsItem *item : canvas.scene()->items())
      if (dynamic_cast<ResistorElement *>(item))
        positions.append(item->pos());
    QCOMPARE(positions.size(), 2);
    QVERIFY(QLineF(positions.at(0), positions.at(1)).length() > 10.0);
    // A drop places the element where it was dropped.
    canvas.placeElementAt(QStringLiteral("resistor"), QPointF(100, 500));
    bool found = false;
    for (QGraphicsItem *item : canvas.scene()->items())
      if (dynamic_cast<ResistorElement *>(item) &&
          item->sceneBoundingRect().contains(QPointF(100, 500)))
        found = true;
    QVERIFY(found);
  }

  void textOnPathSpacesLettersByArcLength() {
    // A curve whose parameter runs very unevenly along its length (control
    // points bunched at one end): percent-of-parameter placement piled the
    // first letters on top of each other.
    QPainterPath path(QPointF(0, 0));
    path.cubicTo(QPointF(5, -2), QPointF(10, -4), QPointF(400, 0));
    TextOnPathItem item;
    item.setPath(path);
    item.setText(QStringLiteral("Along the path"));
    const auto glyphs = item.glyphPlacements();
    QVERIFY(glyphs.size() >= 10);
    for (int i = 1; i < glyphs.size(); ++i) {
      const qreal expected = (glyphs[i - 1].width + glyphs[i].width) / 2.0;
      const qreal actual =
          QLineF(glyphs[i - 1].position, glyphs[i].position).length();
      QVERIFY2(actual > expected * 0.8 && actual < expected * 1.1,
               qPrintable(QStringLiteral("glyph %1: %2 vs %3")
                              .arg(i)
                              .arg(actual)
                              .arg(expected)));
    }
  }

  void staleRecoveryLocksAreCleanedUp() {
    QTemporaryDir dir;
    // A session that crashed before anything needed saving leaves only its
    // lock. Fake one whose owner process no longer exists.
    const QString stale = QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
      QFile lock(dir.filePath(stale + QStringLiteral(".lock")));
      QVERIFY(lock.open(QIODevice::WriteOnly));
      lock.write(QByteArray::number(0x7ffffff0) + "\nFullScreen-Pencil-Draw\n" +
                 QSysInfo::machineHostName().toUtf8() + "\n");
    }
    RecoveryStore live(dir.path()); // this process owns a live session
    const QString liveId = live.createSession();
    RecoveryStore store(dir.path());
    QVERIFY(!QFileInfo::exists(dir.filePath(stale + QStringLiteral(".lock"))));
    QVERIFY(QFileInfo::exists(dir.filePath(liveId + QStringLiteral(".lock"))));
    live.releaseSession(liveId);
  }

  void snapshotsWithoutMetadataAreStillOffered() {
    QTemporaryDir recoveryDir;
    QString snapshot;
    {
      Canvas canvas;
      canvas.registerItem(new QGraphicsRectItem(0, 0, 40, 40));
      AutoSaveManager autosave(&canvas, nullptr, recoveryDir.path());
      autosave.setShouldSaveCheck([] { return true; });
      QVERIFY(autosave.performAutoSave());
      snapshot = autosave.autoSavePath();
    } // crash
    // ...right after the snapshot committed, before its metadata.
    const QFileInfo info(snapshot);
    QVERIFY(QFile::remove(info.dir().filePath(info.completeBaseName() +
                                              QStringLiteral(".json"))));
    Canvas canvas;
    AutoSaveManager autosave(&canvas, nullptr, recoveryDir.path());
    QCOMPARE(autosave.recoverableSnapshots().size(), 1);
  }

  void recoveredDocumentsRememberTheirOriginalFile() {
    QTemporaryDir recoveryDir;
    QTemporaryDir docs;
    const QString original = docs.filePath("drawing.fspd");
    {
      Canvas canvas;
      canvas.registerItem(new QGraphicsRectItem(0, 0, 40, 40));
      QVERIFY(canvas.saveProjectTo(original, false));
      AutoSaveManager autosave(&canvas, nullptr, recoveryDir.path());
      autosave.setShouldSaveCheck([] { return true; });
      QVERIFY(autosave.performAutoSave());
    } // crash
    Canvas canvas;
    AutoSaveManager autosave(&canvas, nullptr, recoveryDir.path());
    autosave.setShouldSaveCheck([] { return true; });
    const QList<RecoverySnapshot> found = autosave.recoverableSnapshots();
    QCOMPARE(found.size(), 1);
    QVERIFY(autosave.recoverSnapshot(found.first()));
    QCOMPARE(canvas.suggestedSavePath(), original);
    // A second crash still names the original document.
    QVERIFY(autosave.performAutoSave());
    const QList<RecoverySnapshot> again =
        autosave.recoveryStore().recoverableSnapshots();
    Q_UNUSED(again); // own session is live; read the metadata directly
    QFile meta(QFileInfo(autosave.autoSavePath())
                   .dir()
                   .filePath(autosave.documentId() + QStringLiteral(".json")));
    QVERIFY(meta.open(QIODevice::ReadOnly));
    QVERIFY(meta.readAll().contains("drawing.fspd"));
  }

  void plainTextExportsAsVectorTextInPdf() {
    Canvas canvas;
    auto *text = new LatexTextItem();
    text->setText(QStringLiteral("Hello vector"));
    text->setPos(100, 100);
    canvas.registerItem(text);
    QTemporaryDir dir;
    const QString path = dir.filePath("text.pdf");
    DocumentExporter exporter(canvas.layerManager(), nullptr, Qt::white);
    const ExportResult result = exporter.exportToFile(path, ExportFormat::Pdf);
    QVERIFY2(result.ok, qPrintable(result.error));
    for (const QString &warning : result.warnings)
      QVERIFY2(!warning.contains(QStringLiteral("text object")),
               qPrintable(warning));
    QFile pdf(path);
    QVERIFY(pdf.open(QIODevice::ReadOnly));
    // Plain text must stay vector: no image object in a text-only PDF.
    // (Whether glyphs are written as embedded text or as outlines depends
    // on the platform's fonts - headless Windows draws outlines - so the
    // test checks for the absence of an image, not for text operators.)
    const QByteArray bytes = pdf.readAll();
    QVERIFY(!bytes.isEmpty());
    QVERIFY(!bytes.contains("/Subtype /Image"));
  }

  // --- Gestures, selection and shortcuts --------------------------------

  void undoDuringADragIsIgnored() {
    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *canvas = window.findChild<Canvas *>();
    QVERIFY(canvas);
    canvas->setShape("Rectangle");
    dragScene(*canvas, QPointF(100, 100), QPointF(160, 160));
    QCOMPARE(countItems<QGraphicsRectItem>(canvas->scene()), 1);

    press(*canvas, QPointF(200, 200));
    holdMove(*canvas, QPointF(260, 260));
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
    canvas->undoLastAction();
    release(*canvas, QPointF(260, 260));
    QCOMPARE(countItems<QGraphicsRectItem>(canvas->scene()), 2);
    canvas->undoLastAction();
    canvas->undoLastAction();
    QCOMPARE(countItems<QGraphicsRectItem>(canvas->scene()), 0);
  }

  void escapeCancelsAShapeBeingDragged() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setShape("Rectangle");
    press(canvas, QPointF(100, 100));
    holdMove(canvas, QPointF(180, 180));
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 0);
    holdMove(canvas, QPointF(220, 220));
    release(canvas, QPointF(220, 220));
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 0);
    // The next gesture works as usual.
    dragScene(canvas, QPointF(100, 100), QPointF(160, 160));
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 1);
  }

  void escapeCancelsAMoveBeingDragged() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(200, 200));
    canvas.setShape("Selection");
    press(canvas, QPointF(240, 240));
    holdMove(canvas, QPointF(300, 280));
    QVERIFY(box->pos() != QPointF(200, 200));
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QCOMPARE(box->pos(), QPointF(200, 200));
    holdMove(canvas, QPointF(340, 300));
    release(canvas, QPointF(340, 300));
    QCOMPARE(box->pos(), QPointF(200, 200));
    // A later drag starts from where the item really is.
    dragScene(canvas, QPointF(240, 240), QPointF(260, 240));
    QCOMPARE(box->pos(), QPointF(220, 200));
  }

  void escapeCancelsAnObjectEraseSweep() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(200, 200));
    canvas.setEraserTool();
    press(canvas, QPointF(240, 240));
    QVERIFY(!box->scene());
    QTest::keyClick(&canvas, Qt::Key_Escape);
    release(canvas, QPointF(240, 240));
    QCOMPARE(box->scene(), canvas.scene());
  }

  void shiftClickAddsAndRemovesFromTheSelection() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *a = addBox(canvas, QPointF(100, 100));
    QGraphicsRectItem *b = addBox(canvas, QPointF(300, 100));
    canvas.setShape("Selection");
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(140, 140)));
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::ShiftModifier,
                      canvas.mapFromScene(QPointF(340, 140)));
    QVERIFY(a->isSelected() && b->isSelected());
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::ShiftModifier,
                      canvas.mapFromScene(QPointF(140, 140)));
    QVERIFY(!a->isSelected() && b->isSelected());
  }

  void zOrderShortcutsReorderTheSelection() {
    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.activateWindow();
    auto *canvas = window.findChild<Canvas *>();
    QGraphicsRectItem *bottom = addBox(*canvas, QPointF(100, 100));
    QGraphicsRectItem *top = addBox(*canvas, QPointF(120, 120));
    canvas->setShape("Selection");
    bottom->setSelected(true);
    QVERIFY(bottom->zValue() < top->zValue());
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_BracketRight, Qt::ControlModifier);
    QVERIFY(bottom->zValue() > top->zValue());
    QTest::keyClick(canvas, Qt::Key_BracketLeft, Qt::ControlModifier);
    QVERIFY(bottom->zValue() < top->zValue());
  }

  void shiftConstrainsShapesAndAltDrawsFromTheCentre() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setShape("Rectangle");
    press(canvas, QPointF(200, 200));
    holdMove(canvas, QPointF(300, 240), Qt::ShiftModifier);
    release(canvas, QPointF(300, 240), Qt::ShiftModifier);
    auto *rect = findItem<QGraphicsRectItem>(canvas.scene());
    QVERIFY(rect);
    QCOMPARE(rect->rect().width(), rect->rect().height());

    canvas.setShape("Circle");
    press(canvas, QPointF(400, 300));
    holdMove(canvas, QPointF(440, 320), Qt::AltModifier);
    release(canvas, QPointF(440, 320), Qt::AltModifier);
    QGraphicsEllipseItem *ellipse = nullptr;
    for (QGraphicsItem *item : canvas.scene()->items())
      if (auto *e = dynamic_cast<QGraphicsEllipseItem *>(item))
        if (e->isVisible())
          ellipse = e;
    QVERIFY(ellipse);
    QCOMPARE(ellipse->rect().center(), QPointF(400, 300));
    QCOMPARE(ellipse->rect().size(), QSizeF(80, 40));

    canvas.setShape("Line");
    press(canvas, QPointF(100, 400));
    holdMove(canvas, QPointF(300, 405), Qt::ShiftModifier);
    release(canvas, QPointF(300, 405), Qt::ShiftModifier);
    auto *line = findItem<QGraphicsLineItem>(canvas.scene());
    QVERIFY(line);
    QVERIFY(qAbs(line->line().dy()) < 1e-6);
  }

  void shiftKeepsAMoveOnOneAxis() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(200, 200));
    canvas.setShape("Selection");
    press(canvas, QPointF(240, 240));
    holdMove(canvas, QPointF(330, 260), Qt::ShiftModifier);
    release(canvas, QPointF(330, 260), Qt::ShiftModifier);
    QCOMPARE(box->pos(), QPointF(290, 200));
  }

  void arrowKeysNudgeTheSelectionInsteadOfScrolling() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(200, 200));
    canvas.setShape("Selection");
    box->setSelected(true);
    const int scrollX = canvas.horizontalScrollBar()->value();
    QTest::keyClick(&canvas, Qt::Key_Right);
    QTest::keyClick(&canvas, Qt::Key_Down, Qt::ShiftModifier);
    QCOMPARE(box->pos(), QPointF(201, 205));
    QCOMPARE(canvas.horizontalScrollBar()->value(), scrollX);

    // A held key is a single undo step.
    for (int i = 0; i < 5; ++i) {
      QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier,
                       QString(), i > 0);
      QApplication::sendEvent(&canvas, &repeat);
    }
    QCOMPARE(box->pos(), QPointF(196, 205));
    canvas.undoLastAction();
    QCOMPARE(box->pos(), QPointF(201, 205));
    canvas.undoLastAction();
    canvas.undoLastAction();
    QCOMPARE(box->pos(), QPointF(200, 200));
    canvas.redoLastAction();
    QCOMPARE(box->pos(), QPointF(201, 200));
  }

  void middleAndSpaceDragsPanWithoutDrawing() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.scene()->setSceneRect(0, 0, 3000, 2000);
    canvas.setPenTool();
    canvas.centerOn(1500, 1000);
    QScrollBar *bar = canvas.horizontalScrollBar();
    auto drag = [&canvas](Qt::MouseButton button) {
      const QPoint from(300, 300), to(240, 300);
      QTest::mousePress(canvas.viewport(), button, Qt::NoModifier, from);
      QMouseEvent move(QEvent::MouseMove, QPointF(to),
                       QPointF(canvas.viewport()->mapToGlobal(to)),
                       Qt::NoButton, button, Qt::NoModifier);
      QApplication::sendEvent(canvas.viewport(), &move);
      QTest::mouseRelease(canvas.viewport(), button, Qt::NoModifier, to);
    };
    int before = bar->value();
    drag(Qt::MiddleButton);
    QCOMPARE(bar->value(), before + 60);

    QTest::keyPress(&canvas, Qt::Key_Space);
    before = bar->value();
    drag(Qt::LeftButton);
    QTest::keyRelease(&canvas, Qt::Key_Space);
    QCOMPARE(bar->value(), before + 60);
    QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 0);
  }

  void zoomToFitShowsEverythingWithoutMagnifying() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.scene()->setSceneRect(0, 0, 3000, 2000);
    addBox(canvas, QPointF(100, 100));
    canvas.zoomToFit();
    QCOMPARE(canvas.getCurrentZoom(), 100.0);
    addBox(canvas, QPointF(2800, 1800));
    canvas.zoomToFit();
    QVERIFY(canvas.getCurrentZoom() < 100.0);
    const QRect view = canvas.viewport()->rect();
    QVERIFY(view.contains(canvas.mapFromScene(QPointF(100, 100))));
    QVERIFY(view.contains(canvas.mapFromScene(QPointF(2880, 1880))));
  }

  void gradientsAreVisibleWithBlackAndWhiteInk() {
    for (const Qt::BrushStyle style : {Qt::LinearGradientPattern,
                                      Qt::RadialGradientPattern,
                                      Qt::ConicalGradientPattern}) {
      for (QColor ink : {QColor(Qt::white), QColor(Qt::black)}) {
        ink.setAlpha(96);
        const QBrush brush = makeFillBrush(style, ink);
        QCOMPARE(brush.style(), style);
        const QGradientStops stops = brush.gradient()->stops();
        QCOMPARE(stops.first().second, ink);
        QVERIFY(stops.at(1).second.rgb() != ink.rgb());
        QCOMPARE(stops.at(1).second.alpha(), ink.alpha());
      }
    }
  }

  void fillStyleAppliesToNewAndSelectedShapes() {
    Canvas canvas;
    showCanvas(canvas);
    ToolPanel panel;
    connect(&panel, &ToolPanel::fillStyleSelected, &canvas,
            [&canvas](Qt::BrushStyle style) { canvas.setFillStyle(style); });
    auto *combo = panel.findChild<QComboBox *>("fillStyleCombo");
    QVERIFY(combo);
    const auto choose = [combo](Qt::BrushStyle style) {
      combo->setCurrentIndex(combo->findData(static_cast<int>(style)));
      emit combo->activated(combo->currentIndex());
    };

    canvas.setPenColor(Qt::red);
    choose(Qt::CrossPattern);
    canvas.setShape("Rectangle");
    dragScene(canvas, {100, 100}, {200, 200});
    auto *outline = findItem<QGraphicsRectItem>(canvas.scene());
    QVERIFY(outline);
    QCOMPARE(outline->brush().style(), Qt::NoBrush);

    canvas.scene()->clearSelection();
    canvas.setShapeFillColor(Qt::blue);
    canvas.setShape("Diamond");
    dragScene(canvas, {300, 100}, {400, 200});
    auto *diamond = findItem<QGraphicsPolygonItem>(canvas.scene());
    QVERIFY(diamond);
    QCOMPARE(diamond->brush(), QBrush(Qt::blue, Qt::CrossPattern));
    QCOMPARE(diamond->pen().color(), QColor(Qt::red));
    QCOMPARE(canvas.currentBrush(), QBrush(Qt::red, Qt::CrossPattern));

    canvas.setShape("Selection");
    outline->setSelected(true);
    diamond->setSelected(true);
    choose(Qt::LinearGradientPattern);
    QCOMPARE(outline->brush().style(), Qt::NoBrush);
    const QBrush gradient = diamond->brush();
    QCOMPARE(gradient.style(), Qt::LinearGradientPattern);
    QCOMPARE(gradient.gradient()->coordinateMode(), QGradient::ObjectBoundingMode);
    QCOMPARE(gradient.gradient()->stops().first().second, QColor(Qt::blue));
    canvas.undoLastAction();
    QCOMPARE(diamond->brush().style(), Qt::CrossPattern);
    // Refreshing the displayed colour must not reapply the dropdown.
    panel.updateColorDisplay(Qt::yellow);
    QCOMPARE(diamond->brush().style(), Qt::CrossPattern);
    canvas.redoLastAction();
    QCOMPARE(diamond->brush(), gradient);
    canvas.setFillStyle(Qt::Dense4Pattern, false); // editing the PDF
    QCOMPARE(canvas.currentBrush().style(), Qt::Dense4Pattern);
    QCOMPARE(diamond->brush(), gradient);

    canvas.setOpacity(80);
    for (const auto &stop : diamond->brush().gradient()->stops())
      QCOMPARE(stop.second.alpha(), 80);
    canvas.undoLastAction();
    QCOMPARE(diamond->brush(), gradient);
  }

  void colorPreviewTooltipShowsTheCurrentHexValue() {
    ToolPanel panel;
    QLabel *preview = nullptr;
    for (QLabel *label : panel.findChildren<QLabel *>()) {
      if (label->toolTip().contains("(K)"))
        preview = label;
    }
    QVERIFY(preview);
    QVERIFY(preview->toolTip().contains("#ffffff"));

    QToolButton *red = nullptr;
    for (QToolButton *swatch :
         panel.findChildren<QToolButton *>("colorSwatch")) {
      if (swatch->toolTip() == "Red")
        red = swatch;
    }
    QVERIFY(red);
    red->click();
    QVERIFY(preview->toolTip().contains("#e03131"));
    QVERIFY(preview->toolTip().contains("(K)"));

    // Clicking the preview still opens the picker.
    QTimer::singleShot(0, &panel, [] {
      auto *dialog =
          qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      dialog->setCurrentColor(QColor("#12ab9f"));
      dialog->accept();
    });
    QTest::mouseClick(preview, Qt::LeftButton);
    QVERIFY(preview->toolTip().contains("#12ab9f"));
    QVERIFY(!preview->toolTip().contains("#e03131"));

    ThemeManager::instance().toggleTheme();
    const QString afterThemeChange = preview->toolTip();
    ThemeManager::instance().toggleTheme();
    QVERIFY(afterThemeChange.contains("#12ab9f"));
  }

  void toolbarStyleChangesApplyToTheSelectionAndUndo() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(100, 100));
    QGraphicsRectItem *other = addBox(canvas, QPointF(300, 100));
    box->setPen(QPen(Qt::white, 3));
    auto *text = new LatexTextItem();
    text->setText("label");
    text->setTextColor(Qt::white);
    text->setPos(100, 300);
    canvas.registerItem(text);
    canvas.setShape("Selection");
    box->setSelected(true);
    text->setSelected(true);

    canvas.setPenColor(Qt::red);
    QCOMPARE(box->pen().color(), QColor(Qt::red));
    QCOMPARE(box->brush().color(), QColor(Qt::red));
    QCOMPARE(text->textColor(), QColor(Qt::red));
    QCOMPARE(other->brush().color(), QColor(Qt::blue));
    canvas.undoLastAction();
    QCOMPARE(box->brush().color(), QColor(Qt::blue));
    QCOMPARE(text->textColor(), QColor(Qt::white));

    // Dragging the opacity slider is one undo step.
    for (int alpha : {200, 150, 100})
      canvas.setOpacity(alpha);
    QCOMPARE(box->brush().color().alpha(), 100);
    canvas.undoLastAction();
    QCOMPARE(box->brush().color().alpha(), 255);
    QCOMPARE(text->textColor().alpha(), 255);

    canvas.increaseBrushSize();
    canvas.increaseBrushSize();
    QCOMPARE(box->pen().widthF(), qreal(canvas.getCurrentBrushSize()));
    canvas.undoLastAction();
    QCOMPARE(box->pen().widthF(), 3.0);
    canvas.redoLastAction();
    QCOMPARE(box->pen().widthF(), qreal(canvas.getCurrentBrushSize()));
  }

  void styleChangesWithADrawingToolLeaveObjectsAlone() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    box->setSelected(true);
    canvas.setPenTool();
    canvas.setPenColor(Qt::red);
    QCOMPARE(box->brush().color(), QColor(Qt::blue));
  }

  void doubleClickOnEmptyCanvasStartsText() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setShape("Selection");
    QTest::mouseDClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                       canvas.mapFromScene(QPointF(300, 300)));
    auto *text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text);
    QVERIFY(text->isEditing());
    canvas.finishInlineEditing();
  }

  void arrowKeysNudgeTextAfterItWasEditedButNotWhileEditing() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.activateWindow();
    canvas.setFocus();
    canvas.setShape("Selection");
    QTest::mouseDClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                       canvas.mapFromScene(QPointF(300, 300)));
    auto *text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text && text->isEditing());
    QApplication::processEvents(); // the editor takes focus asynchronously
    QTRY_VERIFY(canvas.scene()->focusItem());
    const QPointF at = text->pos();
    text->setSelected(true);
    QTest::keyClick(&canvas, Qt::Key_Left);
    QCOMPARE(text->pos(), at);

    for (QGraphicsItem *child : text->childItems())
      if (auto *proxy = dynamic_cast<QGraphicsProxyWidget *>(child))
        QTest::keyClicks(proxy->widget(), "abc");
    canvas.finishInlineEditing();
    text->setSelected(true);
    text->setFocus();
    QTest::keyClick(&canvas, Qt::Key_Right);
    QCOMPARE(text->pos(), at + QPointF(1, 0));
  }

  void layerPanelKeepsTheSelectionHighlightedAfterReordering() {
    Canvas canvas;
    showCanvas(canvas);
    LayerPanel panel(canvas.layerManager());
    panel.setCanvas(&canvas);
    panel.setItemStore(canvas.itemStore());
    QGraphicsRectItem *box = addBox(canvas, QPointF(100, 100));
    addBox(canvas, QPointF(120, 120));
    panel.refreshLayerList();
    canvas.setShape("Selection");
    box->setSelected(true);
    auto *tree = panel.findChild<QTreeWidget *>();
    QVERIFY(tree);
    QCOMPARE(tree->selectedItems().size(), 1);
    canvas.bringToFront();
    QCOMPARE(tree->selectedItems().size(), 1);
  }

  void diamondToolDrawsASavableFourPointShape() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setDiamondTool();
    press(canvas, QPointF(100, 100));
    holdMove(canvas, QPointF(220, 160), Qt::ShiftModifier);
    release(canvas, QPointF(220, 160), Qt::ShiftModifier);
    auto *diamond = findItem<QGraphicsPolygonItem>(canvas.scene());
    QVERIFY(diamond);
    QCOMPARE(diamond->polygon().size(), 4);
    QCOMPARE(diamond->polygon().boundingRect(), QRectF(100, 100, 120, 120));
    std::unique_ptr<QGraphicsItem> loaded(ProjectSerializer::deserializeItem(
        ProjectSerializer::serializeItem(diamond)));
    auto *copy = dynamic_cast<QGraphicsPolygonItem *>(loaded.get());
    QVERIFY(copy);
    QCOMPARE(copy->polygon(), diamond->polygon());
    canvas.undoLastAction();
    QCOMPARE(countItems<QGraphicsPolygonItem>(canvas.scene()), 0);
  }

  void strokeStyleCoversShapesButNotFreehandOrArrowHeads() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setStrokeStyle(Qt::DashLine);
    canvas.setShape("Rectangle");
    dragScene(canvas, QPointF(50, 50), QPointF(150, 120));
    auto *rect = findItem<QGraphicsRectItem>(canvas.scene());
    QVERIFY(rect);
    QCOMPARE(rect->pen().style(), Qt::CustomDashLine);
    canvas.setArrowTool();
    dragScene(canvas, QPointF(200, 200), QPointF(350, 200));
    auto *arrow = findItem<QGraphicsItemGroup>(canvas.scene());
    QVERIFY(arrow);
    auto *head = findItem<QGraphicsPolygonItem>(canvas.scene());
    QVERIFY(head);
    QCOMPARE(head->pen().style(), Qt::SolidLine);
    canvas.setPenTool();
    dragScene(canvas, QPointF(100, 300), QPointF(300, 330));
    auto *stroke = findItem<QGraphicsPathItem>(canvas.scene());
    QVERIFY(stroke);
    QCOMPARE(stroke->pen().style(), Qt::SolidLine);

    // Restyling a selection follows the same rule, and is undoable.
    canvas.setShape("Selection");
    canvas.selectAll();
    canvas.setStrokeStyle(Qt::SolidLine);
    QCOMPARE(rect->pen().style(), Qt::SolidLine);
    canvas.setStrokeStyle(Qt::DotLine);
    QCOMPARE(rect->pen().style(), Qt::CustomDashLine);
    QCOMPARE(head->pen().style(), Qt::SolidLine);
    QCOMPARE(stroke->pen().style(), Qt::SolidLine);
    canvas.undoLastAction();
    QCOMPARE(rect->pen().style(), Qt::SolidLine);
  }

  void restylingAHighlighterStrokeKeepsItAHighlighter() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setHighlighterTool();
    dragScene(canvas, QPointF(100, 100), QPointF(300, 100));
    auto *stroke = findItem<QGraphicsPathItem>(canvas.scene());
    QVERIFY(stroke);
    // The tag survives saving, or reopened strokes would lose the rule.
    std::unique_ptr<QGraphicsItem> loaded(ProjectSerializer::deserializeItem(
        ProjectSerializer::serializeItem(stroke)));
    QVERIFY(loaded && loaded->data(AppConstants::HighlighterDataKey).toBool());

    canvas.setShape("Selection");
    stroke->setSelected(true);
    const int alpha = stroke->pen().color().alpha();
    for (int i = 0; i < 4; ++i)
      canvas.increaseBrushSize();
    QCOMPARE(stroke->pen().widthF(), canvas.getCurrentBrushSize() * 3.0);
    canvas.setOpacity(255);
    QCOMPARE(stroke->pen().color().alpha(), alpha);
  }

  void altDragLeavesTheOriginalAndDropsACopy() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    press(canvas, QPointF(140, 140), Qt::AltModifier);
    holdMove(canvas, QPointF(340, 240), Qt::AltModifier);
    release(canvas, QPointF(340, 240), Qt::AltModifier);
    QCOMPARE(box->pos(), QPointF(100, 100));
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 2);
    const auto selected = canvas.scene()->selectedItems();
    QCOMPARE(selected.size(), 1);
    QVERIFY(selected.first() != box);
    QCOMPARE(selected.first()->pos(), QPointF(300, 200));
    canvas.undoLastAction();
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 1);
    QCOMPARE(box->pos(), QPointF(100, 100));
  }

  void flipMirrorsTheSelectionAboutItsCentre() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *left = addBox(canvas, QPointF(100, 100));
    QGraphicsRectItem *right = addBox(canvas, QPointF(300, 200));
    auto *text = new LatexTextItem();
    text->setText("abc");
    text->setPos(100, 300);
    canvas.registerItem(text);
    canvas.setShape("Selection");
    left->setSelected(true);
    right->setSelected(true);
    const QPointF leftAt = left->sceneBoundingRect().center();
    const QPointF rightAt = right->sceneBoundingRect().center();
    canvas.flipSelectionHorizontally();
    QCOMPARE(left->sceneBoundingRect().center(),
             QPointF(rightAt.x(), leftAt.y()));
    QCOMPARE(right->sceneBoundingRect().center(),
             QPointF(leftAt.x(), rightAt.y()));
    canvas.undoLastAction();
    QCOMPARE(left->sceneBoundingRect().center(), leftAt);
    canvas.flipSelectionVertically();
    QCOMPARE(left->sceneBoundingRect().center().y(), rightAt.y());

    // Writing is moved, never mirrored.
    text->setSelected(true);
    canvas.flipSelectionHorizontally();
    QVERIFY(text->transform().isIdentity());
  }

  void copyAlsoPutsAPictureOnTheClipboard() {
    Canvas canvas;
    showCanvas(canvas);
    QGraphicsRectItem *box = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    box->setSelected(true);
    canvas.copySelectedItems();
    QVERIFY(box->isSelected());
    const QMimeData *data = QApplication::clipboard()->mimeData();
    QVERIFY(data && data->hasImage());
    const QImage image = qvariant_cast<QImage>(data->imageData());
    QVERIFY(image.width() >= 80 && image.height() >= 80);
    QCOMPARE(image.pixelColor(image.rect().center()), QColor(Qt::blue));
    QCOMPARE(image.pixelColor(1, 1), canvas.backgroundColor());
    // Pasting back still gives an editable object, not the picture.
    canvas.pasteItems();
    QCOMPARE(countItems<QGraphicsRectItem>(canvas.scene()), 2);
    QCOMPARE(countItems<QGraphicsPixmapItem>(canvas.scene()), 0);
  }

  void diamondAndFlipShortcutsReachTheCanvas() {
    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.activateWindow();
    auto *canvas = window.findChild<Canvas *>();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_D);
    dragScene(*canvas, QPointF(100, 100), QPointF(180, 180));
    QCOMPARE(countItems<QGraphicsPolygonItem>(canvas->scene()), 1);

    QGraphicsRectItem *left = addBox(*canvas, QPointF(100, 300));
    QGraphicsRectItem *right = addBox(*canvas, QPointF(300, 300));
    canvas->setShape("Selection");
    left->setSelected(true);
    right->setSelected(true);
    const qreal before = left->sceneBoundingRect().center().x();
    QTest::keyClick(canvas, Qt::Key_H, Qt::ShiftModifier);
    QVERIFY(left->sceneBoundingRect().center().x() > before);
  }

  void scrollingTheToolPanelChangesNoSetting() {
    MainWindow window;
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *panel = window.findChild<ToolPanel *>();
    QVERIFY(panel);
    auto wheel = [](QWidget *target) {
      QWheelEvent event(QPointF(5, 5), target->mapToGlobal(QPointF(5, 5)),
                        QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                        Qt::NoScrollPhase, false);
      QApplication::sendEvent(target, &event);
    };
    const auto combos = panel->findChildren<QComboBox *>();
    QVERIFY(combos.size() >= 3);
    for (QComboBox *combo : combos) {
      const int before = combo->currentIndex();
      wheel(combo);
      QCOMPARE(combo->currentIndex(), before);
    }
    for (QSlider *slider : panel->findChildren<QSlider *>()) {
      const int before = slider->value();
      wheel(slider);
      QCOMPARE(slider->value(), before);
    }
  }

  void bringToFrontKeepsSelectionOrder() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    auto *b = addBox(canvas, QPointF(120, 120));
    auto *c = addBox(canvas, QPointF(140, 140));
    canvas.setShape("Selection");
    a->setSelected(true);
    c->setSelected(true);
    canvas.bringToFront();
    QVERIFY(a->zValue() > b->zValue());
    QVERIFY(c->zValue() > a->zValue());
  }

  void sendToBackKeepsSelectionOrder() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    auto *b = addBox(canvas, QPointF(120, 120));
    auto *c = addBox(canvas, QPointF(140, 140));
    canvas.setShape("Selection");
    a->setSelected(true);
    c->setSelected(true);
    canvas.sendToBack();
    QVERIFY(c->zValue() < b->zValue());
    QVERIFY(a->zValue() < c->zValue());
  }

  void duplicateKeepsStackingOrder() {
    Canvas canvas;
    showCanvas(canvas);
    QList<QGraphicsRectItem *> boxes;
    for (int i = 0; i < 8; ++i) {
      auto *box = addBox(canvas, QPointF(100 + i * 10, 100));
      box->setData(5, i);
      boxes << box;
    }
    canvas.setShape("Selection");
    canvas.selectAll();
    canvas.duplicateSelectedItems();
    QList<QGraphicsItem *> copies = canvas.scene()->selectedItems();
    QCOMPARE(copies.size(), 8);
    std::sort(copies.begin(), copies.end(),
              [](auto *x, auto *y) { return x->zValue() < y->zValue(); });
    for (int i = 1; i < copies.size(); ++i)
      QVERIFY(copies.at(i)->pos().x() > copies.at(i - 1)->pos().x());
  }

  void fastEraserSweepSkipsNothing() {
    Canvas canvas;
    showCanvas(canvas);
    auto *box = addBox(canvas, QPointF(200, 200));
    canvas.setEraserTool();
    press(canvas, QPointF(100, 240));
    holdMove(canvas, QPointF(500, 240));
    release(canvas, QPointF(500, 240));
    QVERIFY(!inScene(canvas, box));
  }

  void lostReleaseStillRecordsMove() {
    Canvas canvas;
    showCanvas(canvas);
    auto *box = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    press(canvas, QPointF(140, 140));
    holdMove(canvas, QPointF(340, 140));
    QTest::mouseMove(canvas.viewport(), canvas.mapFromScene(QPointF(350, 150)));
    press(canvas, QPointF(600, 500));
    release(canvas, QPointF(600, 500));
    canvas.undoLastAction();
    QCOMPARE(box->pos(), QPointF(100, 100));
  }

  void lostReleaseStillKeepsStroke() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setPenTool();
    press(canvas, QPointF(100, 100));
    holdMove(canvas, QPointF(150, 120));
    holdMove(canvas, QPointF(200, 140));
    QMouseEvent move(QEvent::MouseMove, QPointF(300, 300), QPointF(300, 300),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &move);
    dragScene(canvas, QPointF(400, 100), QPointF(500, 140));
    QCOMPARE(countItems<QGraphicsPathItem>(canvas.scene()), 2);
  }

  void eraserRingStaysCentredOnResize() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setEraserTool();
    QTest::mouseMove(canvas.viewport(), canvas.mapFromScene(QPointF(300, 300)));
    QGraphicsEllipseItem *preview = nullptr;
    for (auto *item : canvas.scene()->items())
      if (auto *e = dynamic_cast<QGraphicsEllipseItem *>(item))
        if (e->isVisible())
          preview = e;
    QVERIFY(preview);
    const QPointF before = preview->rect().center();
    canvas.increaseBrushSize();
    canvas.increaseBrushSize();
    canvas.increaseBrushSize();
    QCOMPARE(preview->rect().center(), before);
  }

  void brushTipIsUsedByPen() {
    Canvas canvas;
    showCanvas(canvas);
    BrushTip tip;
    tip.setShape(BrushTipShape::Chisel);
    canvas.setBrushTip(tip);
    canvas.setPenTool();
    dragScene(canvas, QPointF(100, 100), QPointF(300, 200));
    QCOMPARE(countItems<BrushStrokeItem>(canvas.scene()), 1);
  }

  void emptiedTextIsRemovedUndoably() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setTextTool();
    press(canvas, QPointF(200, 200));
    release(canvas, QPointF(200, 200));
    auto *text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text);
    auto *proxy = findItem<QGraphicsProxyWidget>(canvas.scene());
    QVERIFY(proxy);
    proxy->widget()->setProperty("plainText", QString("hello"));
    canvas.finishInlineEditing();
    press(canvas, QPointF(205, 205));
    release(canvas, QPointF(205, 205));
    QVERIFY(text->isEditing());
    QApplication::processEvents(); // the first editor is gone
    proxy = findItem<QGraphicsProxyWidget>(canvas.scene());
    QVERIFY(proxy);
    proxy->widget()->setProperty("plainText", QString());
    canvas.finishInlineEditing();
    QApplication::processEvents();
    QCOMPARE(countItems<LatexTextItem>(canvas.scene()), 0);
    canvas.undoLastAction();
    QCOMPARE(countItems<LatexTextItem>(canvas.scene()), 1);
    QCOMPARE(findItem<LatexTextItem>(canvas.scene())->text(), QString("hello"));
  }

  void textStaysInOneLayer() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setTextTool();
    press(canvas, QPointF(200, 200));
    release(canvas, QPointF(200, 200));
    auto *text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text);
    auto *proxy = findItem<QGraphicsProxyWidget>(canvas.scene());
    QVERIFY(proxy);
    proxy->widget()->setProperty("plainText", QString("hi"));
    canvas.layerManager()->createLayer("Two");
    canvas.layerManager()->setActiveLayer(1);
    canvas.finishInlineEditing();
    QApplication::processEvents();
    int holders = 0;
    for (int i = 0; i < canvas.layerManager()->layerCount(); ++i)
      holders += canvas.layerManager()->layer(i)->items().count(text);
    QCOMPARE(holders, 1);
  }

  void shiftAppliesWithoutMovingPointer() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setShape("Rectangle");
    press(canvas, QPointF(100, 100));
    holdMove(canvas, QPointF(200, 150));
    QTest::keyPress(&canvas, Qt::Key_Shift, Qt::ShiftModifier);
    auto *rect = findItem<QGraphicsRectItem>(canvas.scene());
    QVERIFY(rect);
    QCOMPARE(rect->rect().width(), rect->rect().height());
  }

  void grabbingBesideObjectMovesSelection() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    auto *b = addBox(canvas, QPointF(300, 100));
    canvas.setShape("Selection");
    a->setSelected(true);
    b->setSelected(true);
    dragScene(canvas, QPointF(94, 120), QPointF(94, 220));
    QCOMPARE(a->pos().y(), 200.0);
    QCOMPARE(b->pos().y(), 200.0);
  }

  void deleteDuringDragKeepsMoveHistory() {
    Canvas canvas;
    showCanvas(canvas);
    auto *box = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    press(canvas, QPointF(140, 140));
    holdMove(canvas, QPointF(340, 140));
    canvas.deleteSelectedItems();
    release(canvas, QPointF(340, 140));
    canvas.undoLastAction();
    QVERIFY(inScene(canvas, box));
    canvas.undoLastAction();
    QCOMPARE(box->pos(), QPointF(100, 100));
  }

  void snapToGridWorksZoomedIn() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.toggleSnapToGrid();
    for (int i = 0; i < 8; ++i)
      canvas.zoomIn();
    canvas.centerOn(150, 150);
    canvas.setShape("Rectangle");
    dragScene(canvas, QPointF(108, 108), QPointF(171, 171));
    auto *rect = findItem<QGraphicsRectItem>(canvas.scene());
    QVERIFY(rect);
    QCOMPARE(rect->rect(), QRectF(100, 100, 80, 80));
  }

  void snappedDuplicateKeepsLayout() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(103, 100));
    auto *b = addBox(canvas, QPointF(212, 100));
    canvas.toggleSnapToGrid();
    canvas.setShape("Selection");
    a->setSelected(true);
    b->setSelected(true);
    canvas.duplicateSelectedItems();
    auto copies = canvas.scene()->selectedItems();
    QCOMPARE(copies.size(), 2);
    QCOMPARE(qAbs(copies.at(0)->pos().x() - copies.at(1)->pos().x()), 109.0);
  }

  void dragBesideThinLineMovesIt() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setShape("Line");
    dragScene(canvas, QPointF(100, 100), QPointF(300, 100));
    auto *line = findItem<QGraphicsLineItem>(canvas.scene());
    canvas.setShape("Selection");
    dragScene(canvas, QPointF(200, 106), QPointF(200, 206));
    QCOMPARE(line->pos().y(), 100.0);
  }

  void duplicatedCircuitKeepsWires() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.placeElement("resistor");
    canvas.placeElement("resistor");
    QList<ElectronicsElementItem *> elements;
    for (auto *item : canvas.scene()->items())
      if (auto *e = dynamic_cast<ElectronicsElementItem *>(item))
        elements << e;
    QCOMPARE(elements.size(), 2);
    elements[0]->setPos(100, 100);
    elements[1]->setPos(400, 100);
    auto *wire = new WireItem(elements[0], 1, elements[1], 0);
    canvas.scene()->addItem(wire);
    canvas.addDrawAction(wire);
    canvas.setShape("Selection");
    canvas.selectAll();
    canvas.duplicateSelectedItems();
    QCOMPARE(countItems<WireItem>(canvas.scene()), 2);
    canvas.undoLastAction();
    QCOMPARE(countItems<WireItem>(canvas.scene()), 1);
    canvas.selectAll();
    canvas.copySelectedItems();
    canvas.pasteItems();
    QCOMPARE(countItems<WireItem>(canvas.scene()), 2);
  }

  void wireDragUndoMovesElementsBack() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.placeElement("resistor");
    canvas.placeElement("resistor");
    QList<ElectronicsElementItem *> elements;
    for (auto *item : canvas.scene()->items())
      if (auto *e = dynamic_cast<ElectronicsElementItem *>(item))
        elements << e;
    elements[0]->setPos(100, 100);
    elements[1]->setPos(400, 300);
    auto *wire = new WireItem(elements[0], 1, elements[1], 0);
    canvas.scene()->addItem(wire);
    canvas.addDrawAction(wire);
    canvas.setShape("Selection");
    const QPointF on = wire->mapToScene(wire->path().pointAtPercent(0.5));
    press(canvas, on);
    QApplication::processEvents();
    holdMove(canvas, on + QPointF(0, 60));
    release(canvas, on + QPointF(0, 60));
    QVERIFY(elements[0]->pos() != QPointF(100, 100));
    canvas.undoLastAction();
    QCOMPARE(elements[0]->pos(), QPointF(100, 100));
    QCOMPARE(elements[1]->pos(), QPointF(400, 300));
  }

  void brushStrokeIsContinuousAndRestylable() {
    Canvas canvas;
    showCanvas(canvas);
    BrushTip tip;
    tip.setShape(BrushTipShape::Chisel);
    canvas.setBrushTip(tip);
    canvas.setPenTool();
    canvas.setPenColor(Qt::red);
    for (int i = 0; i < 6; ++i)
      canvas.increaseBrushSize();
    dragScene(canvas, QPointF(100, 100), QPointF(300, 100), 3);
    auto *stroke = findItem<BrushStrokeItem>(canvas.scene());
    QVERIFY(stroke);
    QVERIFY(stroke->boundingRect().height() < 40);
    QVERIFY(stroke->boundingRect().width() < 240);
    // continuous: no gaps along a fast stroke
    for (int x = 105; x < 295; ++x) {
      bool inked = false;
      for (int y = 85; y < 115 && !inked; ++y) {
        const QPointF local = QPointF(x, y) - stroke->imageRect().topLeft();
        inked = stroke->image().rect().contains(local.toPoint()) &&
                qAlpha(stroke->image().pixel(local.toPoint())) > 100;
      }
      QVERIFY2(inked, qPrintable(QString::number(x)));
    }
    canvas.setShape("Selection");
    stroke->setSelected(true);
    canvas.setPenColor(Qt::green);
    QCOMPARE(stroke->color().rgb(), QColor(Qt::green).rgb());
    canvas.undoLastAction();
    QCOMPARE(stroke->color().rgb(), QColor(Qt::red).rgb());
    canvas.setFillTool();
    canvas.setFillBrush(QBrush(Qt::blue));
    press(canvas, QPointF(200, 100));
    release(canvas, QPointF(200, 100));
    QCOMPARE(stroke->color().rgb(), QColor(Qt::blue).rgb());
    canvas.undoLastAction();
    QCOMPARE(stroke->color().rgb(), QColor(Qt::red).rgb());
    canvas.undoLastAction();
    QVERIFY(!inScene(canvas, stroke));
    canvas.redoLastAction();
    QVERIFY(inScene(canvas, stroke));
  }

  void multiSelectionResizeIsOneUndoStep() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    auto *b = addBox(canvas, QPointF(300, 100));
    canvas.setShape("Selection");
    a->setSelected(true);
    b->setSelected(true);
    const QRectF ra = a->sceneBoundingRect(), rb = b->sceneBoundingRect();
    dragScene(canvas, ra.bottomRight(), ra.bottomRight() + QPointF(40, 40));
    QVERIFY(a->sceneBoundingRect() != ra);
    canvas.undoLastAction();
    QCOMPARE(a->sceneBoundingRect(), ra);
    QCOMPARE(b->sceneBoundingRect(), rb);
  }

  void flippingArrowTwiceRestoresIt() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setArrowTool();
    dragScene(canvas, QPointF(100, 100), QPointF(300, 200));
    auto *group = findItem<QGraphicsItemGroup>(canvas.scene());
    const QRectF before = group->sceneBoundingRect();
    canvas.setShape("Selection");
    group->setSelected(true);
    canvas.flipSelectionHorizontally();
    canvas.flipSelectionHorizontally();
    QCOMPARE(group->sceneBoundingRect().toRect(), before.toRect());
    canvas.undoLastAction();
    canvas.undoLastAction();
    QCOMPARE(group->sceneBoundingRect().toRect(), before.toRect());
  }

  void pixelEraseUndoRestoresPixels() {
    Canvas canvas;
    showCanvas(canvas);
    auto *image = addOpaqueImage(canvas, QRectF(100, 100, 200, 100));
    canvas.setPixelEraserTool();
    press(canvas, QPointF(150, 150));
    holdMove(canvas, QPointF(250, 150));
    release(canvas, QPointF(250, 150));
    QCOMPARE(alphaAt(image, QPointF(200, 150)), 0);
    canvas.undoLastAction();
    QCOMPARE(alphaAt(image, QPointF(200, 150)), 255);
  }

  void nudgeIsUndoable() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    canvas.setShape("LassoSelection");
    a->setSelected(true);
    QTest::keyClick(&canvas, Qt::Key_Right);
    canvas.undoLastAction();
    QCOMPARE(a->pos(), QPointF(100, 100));
  }

  void typedTextCanBeDraggedInSelectionTool() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.setShape("Selection");
    QTest::mouseDClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                       canvas.mapFromScene(QPointF(200, 200)));
    auto *text = findItem<LatexTextItem>(canvas.scene());
    QVERIFY(text);
    auto *proxy = findItem<QGraphicsProxyWidget>(canvas.scene());
    proxy->widget()->setProperty("plainText", QString("abc"));
    canvas.finishInlineEditing();
    press(canvas, QPointF(215, 212));
    holdMove(canvas, QPointF(315, 312));
    release(canvas, QPointF(315, 312));
    QCOMPARE(text->pos(), QPointF(300, 300));
  }

  void newCanvasKeepsPenVisible() {
    Canvas canvas;
    showCanvas(canvas);
    canvas.newCanvas(800, 600, Qt::white);
    QCOMPARE(canvas.getCurrentColor().rgb(), QColor(Qt::black).rgb());
    canvas.newCanvas(800, 600, Qt::black);
    QCOMPARE(canvas.getCurrentColor().rgb(), QColor(Qt::white).rgb());
  }

  void lockSurvivesToolSwitchAndUndoes() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    a->setSelected(true);
    canvas.lockSelectedItems();
    canvas.setPenTool();
    canvas.setShape("Selection");
    canvas.selectAll();
    QVERIFY(!a->isSelected());
    canvas.undoLastAction();
    canvas.selectAll();
    QVERIFY(a->isSelected());
  }

  void objectsStaySelectableAfterToolSwitches() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    canvas.setEraserTool();
    canvas.setPanTool();
    canvas.setShape("Selection");
    canvas.selectAll();
    QVERIFY(a->isSelected());
  }

  void repeatedPasteCascades() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    a->setSelected(true);
    canvas.copySelectedItems();
    canvas.pasteItems();
    const QPointF first = canvas.scene()->selectedItems().first()->pos();
    canvas.pasteItems();
    QCOMPARE(canvas.scene()->selectedItems().first()->pos(),
             first + QPointF(20, 20));
  }

  void contextMenuPastesAtMenuPosition() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = addBox(canvas, QPointF(100, 100));
    canvas.setShape("Selection");
    a->setSelected(true);
    canvas.copySelectedItems();
    canvas.deselectAll();
    const QPoint at = canvas.mapFromScene(QPointF(500, 400));
    bool triggered = false;
    QTimer::singleShot(0, [&]() {
      auto *menu = QApplication::activePopupWidget();
      if (!menu)
        return;
      for (auto *action : menu->actions())
        if (action->text() == "Paste") {
          QCursor::setPos(menu->mapToGlobal(QPoint(5, 5)));
          action->trigger();
          triggered = true;
        }
      menu->close();
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, at,
                            canvas.viewport()->mapToGlobal(at));
    QApplication::sendEvent(canvas.viewport(), &event);
    QVERIFY(triggered);
    const auto selected = canvas.scene()->selectedItems();
    QCOMPARE(selected.size(), 1);
    QCOMPARE(selected.first()->sceneBoundingRect().center().toPoint(),
             QPoint(500, 400));
  }

  void droppedProjectFileOpens() {
    QTemporaryDir dir;
    const QString file = dir.filePath("a.fspd");
    Canvas source;
    showCanvas(source);
    addBox(source, QPointF(100, 100));
    QVERIFY(source.saveProjectTo(file, false));
    Canvas canvas;
    showCanvas(canvas);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton,
                          Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &enter);
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton,
                    Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &drop);
    QTRY_COMPARE(canvas.currentFilePath(), file);
  }

#ifdef HAVE_QT_SVG
  void onlySuccessfulSvgImportsUpdateRecentFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("drawing.svg");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("not an SVG") > 0);
    file.close();

    Canvas canvas;
    showCanvas(canvas);
    auto &recent = RecentFilesManager::instance();
    // Removing the test paths alone would lose any evicted entries.
    const QStringList original = recent.recentFiles();
    const auto restore = qScopeGuard([&]() {
      recent.clearRecentFiles();
      for (auto it = original.crbegin(); it != original.crend(); ++it)
        recent.addRecentFile(*it);
    });
    QSignalSpy changed(&recent, &RecentFilesManager::recentFilesChanged);
    answerNextMessageBox(QMessageBox::Ok);
    canvas.openRecentFile(path);
    QCOMPARE(recent.recentFiles(), original);
    QCOMPARE(changed.count(), 0);

    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' "
                           "width='16' height='16'>"
                           "<rect width='16' height='16'/></svg>";
    QCOMPARE(file.write(svg), svg.size());
    file.close();
    recent.addRecentFile(path);
    recent.addRecentFile(dir.filePath("newer.png"));
    const QStringList before = recent.recentFiles();
    changed.clear();
    Layer *layer = canvas.layerManager()->activeLayer();
    QVERIFY(layer);
    layer->setLocked(true);
    canvas.openRecentFile(path);
    QCOMPARE(recent.recentFiles(), before);
    QCOMPARE(changed.count(), 0);

    layer->setLocked(false);
    canvas.openRecentFile(path);
    QCOMPARE(countItems<QGraphicsPixmapItem>(canvas.scene()), 1);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(recent.recentFiles().value(0), path);
    QCOMPARE(recent.recentFiles().count(path), 1);
  }
#endif

  void colorSelectOnOpenedPhotoSurvivesNewCanvas() {
    QTemporaryDir dir;
    const QString path = dir.filePath("photo.png");
    QImage photo(200, 150, QImage::Format_ARGB32);
    photo.fill(Qt::red);
    QVERIFY(photo.save(path));
    Canvas canvas;
    showCanvas(canvas);
    canvas.openRecentFile(path);
    canvas.setColorSelectTool();
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(100, 75)));
    QVERIFY(canvas.hasActiveColorSelection());
    canvas.newCanvas(800, 600, Qt::black);
    QCoreApplication::processEvents();
  }

  void eraserRemovesAnnotationsNotThePhoto() {
    Canvas canvas;
    showCanvas(canvas);
    auto *photo = addOpaqueImage(canvas, QRectF(100, 100, 300, 200));
    auto *line = new QGraphicsLineItem(0, 0, 0, 100);
    line->setPen(QPen(Qt::white, 4));
    line->setPos(250, 150);
    canvas.registerItem(line);
    canvas.setEraserTool();
    dragScene(canvas, QPointF(200, 200), QPointF(300, 200));
    QVERIFY(!inScene(canvas, line));
    QVERIFY(inScene(canvas, photo));
  }

  void eraserInsideEmptyBoxLeavesIt() {
    Canvas canvas;
    showCanvas(canvas);
    auto *box = new QGraphicsRectItem(0, 0, 300, 200);
    box->setPen(QPen(Qt::white, 3));
    box->setPos(100, 100);
    canvas.registerItem(box);
    canvas.setEraserTool();
    dragScene(canvas, QPointF(200, 200), QPointF(300, 200));
    QVERIFY(inScene(canvas, box));
    dragScene(canvas, QPointF(80, 200), QPointF(120, 200));
    QVERIFY(!inScene(canvas, box));
  }

  void pressInsideBoxPicksInnerObject() {
    Canvas canvas;
    showCanvas(canvas);
    auto *inner = new QGraphicsRectItem(0, 0, 60, 40);
    inner->setPen(QPen(Qt::white, 3));
    inner->setBrush(Qt::blue);
    inner->setPos(200, 180);
    canvas.registerItem(inner);
    auto *outer = new QGraphicsRectItem(0, 0, 300, 200);
    outer->setPen(QPen(Qt::white, 3));
    outer->setPos(100, 100);
    canvas.registerItem(outer);
    canvas.setShape("Selection");
    dragScene(canvas, QPointF(230, 200), QPointF(260, 200));
    QCOMPARE(outer->pos(), QPointF(100, 100));
    QCOMPARE(inner->pos(), QPointF(230, 180));
    // Empty space inside a box that holds something is for selecting what is
    // there; a click picks the box, which can then be dragged from there.
    canvas.scene()->clearSelection();
    dragScene(canvas, QPointF(130, 130), QPointF(350, 260));
    QCOMPARE(outer->pos(), QPointF(100, 100));
    QVERIFY(inner->isSelected() && !outer->isSelected());
    dragScene(canvas, QPointF(130, 130), QPointF(130, 130));
    QVERIFY(outer->isSelected() && !inner->isSelected());
    dragScene(canvas, QPointF(130, 130), QPointF(150, 130));
    QCOMPARE(outer->pos(), QPointF(120, 100));
  }

  void groupAndUngroupKeepStacking() {
    Canvas canvas;
    showCanvas(canvas);
    QList<QGraphicsRectItem *> r;
    for (int i = 0; i < 4; ++i) {
      r << new QGraphicsRectItem(0, 0, 50, 50);
      r[i]->setPos(100 + 20 * i, 100);
      canvas.registerItem(r[i]);
    }
    Layer *layer = canvas.layerManager()->activeLayer();
    const auto order = [&] {
      QString out;
      QList<QGraphicsItem *> top;
      for (QGraphicsItem *item : layer->items())
        top << item;
      std::sort(top.begin(), top.end(),
                [](auto *a, auto *b) { return a->zValue() < b->zValue(); });
      for (QGraphicsItem *item : top) {
        if (item->type() == QGraphicsItemGroup::Type) {
          out += '(';
          for (QGraphicsItem *c : item->childItems())
            out += QString::number(r.indexOf(c));
          out += ')';
        } else {
          out += QString::number(r.indexOf(item));
        }
      }
      return out;
    };
    canvas.setShape("Selection");
    r[0]->setSelected(true);
    r[2]->setSelected(true);
    canvas.groupSelectedItems();
    QCOMPARE(order(), QString("1(02)3"));
    canvas.undoLastAction();
    QCOMPARE(order(), QString("0123"));
    canvas.redoLastAction();
    QCOMPARE(order(), QString("1(02)3"));
    canvas.ungroupSelectedItems();
    QCOMPARE(order(), QString("1023"));
    canvas.undoLastAction();
    QCOMPARE(order(), QString("1(02)3"));
    canvas.redoLastAction();
    QCOMPARE(order(), QString("1023"));
  }

  void groupingDoesNotFadeTranslucentLayer() {
    Canvas canvas;
    showCanvas(canvas);
    auto *a = new QGraphicsRectItem(0, 0, 50, 50);
    auto *b = new QGraphicsRectItem(0, 0, 50, 50);
    canvas.registerItem(a);
    canvas.registerItem(b);
    canvas.layerManager()->activeLayer()->setOpacity(0.5);
    canvas.setShape("Selection");
    a->setSelected(true);
    b->setSelected(true);
    canvas.groupSelectedItems();
    QCOMPARE(a->effectiveOpacity(), 0.5);
    canvas.undoLastAction();
    QCOMPARE(a->effectiveOpacity(), 0.5);
    canvas.redoLastAction();
    QCOMPARE(a->effectiveOpacity(), 0.5);
  }

  void rubberBandStartsOverLockedPhoto() {
    Canvas canvas;
    showCanvas(canvas);
    auto *photo = addOpaqueImage(canvas, QRectF(100, 100, 400, 300));
    auto *a = new QGraphicsRectItem(0, 0, 40, 40);
    a->setPos(200, 200);
    canvas.registerItem(a);
    canvas.setShape("Selection");
    photo->setSelected(true);
    canvas.lockSelectedItems();
    dragScene(canvas, QPointF(150, 150), QPointF(300, 300));
    QVERIFY(a->isSelected());
    QCOMPARE(photo->pos(), QPointF(100, 100));
  }

  void colorCutOutWorksOnOpenedPhoto() {
    QTemporaryDir dir;
    const QString path = dir.filePath("photo.png");
    QImage photo(200, 150, QImage::Format_ARGB32);
    photo.fill(Qt::red);
    {
      QPainter p(&photo);
      p.fillRect(QRect(50, 40, 60, 40), Qt::blue);
    }
    QVERIFY(photo.save(path));
    Canvas canvas;
    showCanvas(canvas);
    canvas.openRecentFile(path);
    canvas.setColorSelectTool();
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(80, 60)));
    canvas.extractColorSelectionToNewLayer();
    const auto baseAlpha = [&] {
      for (QGraphicsItem *item : canvas.scene()->items()) {
        auto *p = dynamic_cast<QGraphicsPixmapItem *>(item);
        // The opened photo: the locked picture object.
        if (p && p->data(0).toString() == "locked")
          return qAlpha(p->pixmap().toImage().pixel(80, 60));
      }
      return -1;
    };
    QCOMPARE(baseAlpha(), 0);
    canvas.undoLastAction();
    QCOMPARE(baseAlpha(), 255);
    canvas.redoLastAction();
    QCOMPARE(baseAlpha(), 0);
    canvas.newCanvas(800, 600, Qt::black);
    QCoreApplication::processEvents();
  }

  void arrowDoesNotCoverItsBoundingBox() {
    Canvas canvas;
    showCanvas(canvas);
    auto *node = new QGraphicsRectItem(0, 0, 40, 40);
    node->setBrush(Qt::blue);
    node->setPos(330, 130);
    canvas.registerItem(node);
    canvas.setArrowTool();
    dragScene(canvas, QPointF(100, 100), QPointF(400, 400));
    auto *arrow = findItem<QGraphicsItemGroup>(canvas.scene());
    QVERIFY(arrow);
    canvas.setShape("Selection");
    // Inside the arrow's bounding box, on an object beneath it.
    dragScene(canvas, QPointF(350, 150), QPointF(370, 150));
    QCOMPARE(node->pos(), QPointF(350, 130));
    QCOMPARE(arrow->pos(), QPointF(0, 0));
    // Empty space inside the box starts a rubber band, not an arrow move.
    canvas.scene()->clearSelection();
    dragScene(canvas, QPointF(120, 350), QPointF(180, 390));
    QCOMPARE(arrow->pos(), QPointF(0, 0));
    QVERIFY(!arrow->isSelected());
    // On the shaft it is grabbed as before.
    dragScene(canvas, QPointF(200, 200), QPointF(220, 200));
    QCOMPARE(arrow->pos(), QPointF(20, 0));
  }
};

QTEST_MAIN(TestCanvasInteraction)
#include "test_canvas_interaction.moc"
