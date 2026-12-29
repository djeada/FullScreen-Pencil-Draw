/**
 * @file test_workflows.cpp
 * @brief Editing workflows end to end: photos, cut-outs, diagrams.
 */
#include "../src/core/action.h"
#include "../src/core/item_store.h"
#include "../src/core/layer.h"
#include "../src/core/region_ops.h"
#include "../src/widgets/architecture_elements.h"
#include "../src/widgets/attachments.h"
#include "../src/widgets/canvas.h"
#include "../src/widgets/command_palette.h"
#include "../src/widgets/element_bank_panel.h"
#include "../src/widgets/latex_text_item.h"
#include "../src/widgets/raster_layer_item.h"
#include "../src/widgets/search_bar.h"
#include "../src/widgets/transform_handle_item.h"
#include <QApplication>
#include <QClipboard>
#include <QFontMetricsF>
#include <QGraphicsItemGroup>
#include <QGraphicsPixmapItem>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QToolButton>
#include <algorithm>
#include <cmath>

namespace {

/// A straight arrow built the way the canvas builds one.
QGraphicsItemGroup *makeArrow(const QPointF &start, const QPointF &end) {
  const double angle = std::atan2(end.y() - start.y(), end.x() - start.x());
  QPolygonF head;
  head << end
       << end - QPointF(std::cos(angle - M_PI / 6) * 12,
                        std::sin(angle - M_PI / 6) * 12)
       << end - QPointF(std::cos(angle + M_PI / 6) * 12,
                        std::sin(angle + M_PI / 6) * 12);
  auto *group = new QGraphicsItemGroup();
  group->addToGroup(new QGraphicsLineItem(QLineF(start, end)));
  group->addToGroup(new QGraphicsPolygonItem(head));
  return group;
}

bool near(const QPointF &a, const QPointF &b, qreal within = 1.0) {
  return QLineF(a, b).length() < within;
}

/// A 400x300 white "photo" with a red square at (50,50)-(150,150).
QString writePhoto(const QTemporaryDir &dir) {
  QImage image(400, 300, QImage::Format_RGB32);
  image.fill(Qt::white);
  QPainter painter(&image);
  painter.fillRect(50, 50, 100, 100, Qt::red);
  painter.end();
  const QString path = dir.filePath("photo.png");
  return image.save(path) ? path : QString();
}

/// Document objects only (the canvas also keeps helper items in its scene),
/// bottom first. items() alone does not promise that order.
template <typename T> QList<T *> itemsOfType(const Canvas &canvas) {
  QList<T *> found;
  for (QGraphicsItem *item : canvas.scene()->items())
    if (auto *typed = dynamic_cast<T *>(item);
        typed && canvas.itemStore()->idForItem(item).isValid())
      found.append(typed);
  std::sort(found.begin(), found.end(),
            [](const T *a, const T *b) { return a->zValue() < b->zValue(); });
  return found;
}

/// The photo itself: the lowest picture on the canvas.
QImage photoPixels(const Canvas &canvas) {
  const auto pictures = itemsOfType<QGraphicsPixmapItem>(canvas);
  return pictures.isEmpty() ? QImage() : pictures.first()->pixmap().toImage();
}

QPainterPath rectPath(const QRectF &rect) {
  QPainterPath path;
  path.addRect(rect);
  return path;
}

void show(Canvas &canvas) {
  canvas.resize(900, 700);
  canvas.show();
  QVERIFY(QTest::qWaitForWindowExposed(&canvas));
}

void drag(Canvas &canvas, const QPointF &from, const QPointF &to,
          Qt::KeyboardModifiers modifiers = Qt::NoModifier);

/// Type @p words into the label editor that is open, and close it.
LatexTextItem *finishTyping(const Canvas &canvas, const QString &words) {
  for (LatexTextItem *text : itemsOfType<LatexTextItem>(canvas)) {
    if (!text->isEditing())
      continue;
    for (QGraphicsItem *child : text->childItems())
      if (auto *proxy = dynamic_cast<QGraphicsProxyWidget *>(child))
        if (auto *editor = qobject_cast<QTextEdit *>(proxy->widget()))
          editor->setPlainText(words);
    text->finishEditing();
    QApplication::processEvents();
    return text;
  }
  return nullptr;
}

/// What @p area of the drawing looks like, one pixel per scene unit.
QImage snapshot(const Canvas &canvas, const QRectF &area) {
  QImage image(area.size().toSize(), QImage::Format_RGB32);
  image.fill(Qt::white);
  QPainter painter(&image);
  canvas.scene()->render(&painter, QRectF(image.rect()), area);
  return image;
}

void doubleClick(Canvas &canvas, const QPointF &at) {
  QTest::mouseDClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                     canvas.mapFromScene(at));
}

/// Two boxes side by side with an arrow from the first to the second.
void drawTwoBoxes(Canvas &canvas) {
  canvas.setShape("Rectangle");
  drag(canvas, QPointF(100, 100), QPointF(200, 200));
  drag(canvas, QPointF(400, 100), QPointF(500, 200));
  canvas.setArrowTool();
  drag(canvas, QPointF(150, 150), QPointF(450, 150));
}

QLineF arrowLine(const Canvas &canvas) {
  const auto arrows = itemsOfType<QGraphicsItemGroup>(canvas);
  return arrows.isEmpty()
             ? QLineF()
             : Attachments::sceneLine(Attachments::asConnector(arrows.first()));
}

int opaquePixels(const QGraphicsPixmapItem *item) {
  const QImage image = item->pixmap().toImage();
  int count = 0;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      count += qAlpha(image.pixel(x, y)) > 0;
  return count;
}

/// Group a small picture, inserted at @p centre, with a box beside it.
QGraphicsPixmapItem *insertGrouped(Canvas &canvas, const QPointF &centre) {
  QImage secret(100, 40, QImage::Format_RGB32);
  secret.fill(Qt::white);
  QPainter painter(&secret);
  painter.fillRect(10, 10, 4, 20, Qt::black);
  painter.end();
  QGraphicsPixmapItem *picture = canvas.insertImage(secret, centre, "secret");
  canvas.setShape("Rectangle");
  drag(canvas, QPointF(300, 220), QPointF(340, 260));
  canvas.setShape("Selection");
  picture->setSelected(true);
  itemsOfType<QGraphicsRectItem>(canvas).first()->setSelected(true);
  canvas.groupSelectedItems();
  return picture;
}

void drag(Canvas &canvas, const QPointF &from, const QPointF &to,
          Qt::KeyboardModifiers modifiers) {
  const QPoint a = canvas.mapFromScene(from);
  const QPoint b = canvas.mapFromScene(to);
  QTest::mousePress(canvas.viewport(), Qt::LeftButton, modifiers, a);
  for (int i = 1; i <= 8; ++i) {
    const QPoint p = a + (b - a) * i / 8;
    QMouseEvent move(QEvent::MouseMove, QPointF(p),
                     QPointF(canvas.viewport()->mapToGlobal(p)), Qt::NoButton,
                     Qt::LeftButton, modifiers);
    QApplication::sendEvent(canvas.viewport(), &move);
  }
  QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, modifiers, b);
  QApplication::processEvents();
}

} // namespace

class TestWorkflows : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

  void regionFollowsAScaledAndMovedImage() {
    QImage image(100, 50, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QGraphicsPixmapItem item(QPixmap::fromImage(image));
    item.setPos(10, 20);
    item.setTransform(QTransform::fromScale(2, 2));

    // Scene rect covering the image's left quarter and some space around.
    QPainterPath region;
    region.addRect(QRectF(0, 0, 60, 200));
    const QPainterPath pixels = RegionOps::toPixels(&item, region);
    QCOMPARE(pixels.boundingRect(), QRectF(0, 0, 25, 50));

    const RegionOps::Piece piece = RegionOps::extract(image, pixels);
    QCOMPARE(piece.topLeft, QPoint(0, 0));
    QCOMPARE(piece.pixels.size(), QSize(25, 50));
    QCOMPARE(piece.pixels.pixelColor(24, 49), QColor(Qt::red));

    const QImage holed = RegionOps::erased(image, pixels);
    QCOMPARE(holed.pixelColor(10, 10).alpha(), 0);
    QCOMPARE(holed.pixelColor(30, 10), QColor(Qt::red));
  }

  void regionMissingTheImageIsEmpty() {
    QImage image(40, 40, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QGraphicsPixmapItem item(QPixmap::fromImage(image));
    QPainterPath region;
    region.addRect(QRectF(100, 100, 20, 20));
    QVERIFY(RegionOps::toPixels(&item, region).isEmpty());
  }

  void pixelatingHidesDetailInsideTheRegionOnly() {
    QImage image(128, 128, QImage::Format_ARGB32);
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 128; ++x)
        image.setPixelColor(x, y, (x + y) % 2 ? Qt::black : Qt::white);
    QPainterPath region;
    region.addRect(QRectF(0, 0, 64, 64));
    const QImage hidden = RegionOps::pixelated(image, region);
    // The one-pixel checkerboard is gone inside, untouched outside.
    QCOMPARE(hidden.pixelColor(10, 10), hidden.pixelColor(11, 10));
    QCOMPARE(hidden.pixelColor(100, 100), image.pixelColor(100, 100));
    QCOMPARE(hidden.pixelColor(101, 100), image.pixelColor(101, 100));
  }

  void arrowBetweenBoxesRunsEdgeToEdge() {
    QGraphicsRectItem a(QRectF(0, 0, 100, 60));
    QGraphicsRectItem b(QRectF(300, 0, 100, 60));
    const QLineF snapped =
        Attachments::snapToShapes(QLineF(50, 30, 350, 30), {&a, &b}, 12);
    QVERIFY(near(snapped.p1(), QPointF(100, 30)));
    QVERIFY(near(snapped.p2(), QPointF(300, 30)));
  }

  void arrowDrawnInsideOneBoxIsLeftAlone() {
    QGraphicsRectItem box(QRectF(0, 0, 400, 300));
    const QLineF line(50, 50, 300, 200);
    QCOMPARE(Attachments::snapToShapes(line, {&box}, 12), line);
  }

  void arrowsAndLabelsFollowAMovedShape() {
    QGraphicsScene scene;
    ItemStore store(&scene);
    auto *a = new QGraphicsRectItem(QRectF(0, 0, 100, 60));
    auto *b = new QGraphicsRectItem(QRectF(300, 0, 100, 60));
    QGraphicsItemGroup *arrow = makeArrow(QPointF(100, 30), QPointF(300, 30));
    auto *label = new QGraphicsSimpleTextItem(QStringLiteral("Server"));
    const QList<QGraphicsItem *> items{a, b, arrow, label};
    for (QGraphicsItem *item : items) {
      scene.addItem(item);
      store.registerItem(item);
    }
    Attachments::centreOn(label, b);
    QCOMPARE(Attachments::labelOf(b, items), label);
    const QPointF labelStart = label->pos();

    Attachments::Session session({b}, items, &store);
    QVERIFY(!session.isEmpty());
    session.update(); // nothing has moved yet
    const Attachments::Connector connector = Attachments::asConnector(arrow);
    QVERIFY(connector);
    QCOMPARE(Attachments::sceneLine(connector), QLineF(100, 30, 300, 30));

    b->moveBy(0, 200);
    session.update();
    const QLineF moved = Attachments::sceneLine(connector);
    QVERIFY(Attachments::reaches(Attachments::outline(a), moved.p1(), 1));
    QVERIFY(Attachments::reaches(Attachments::outline(b), moved.p2(), 1));
    QCOMPARE(label->pos(), labelStart + QPointF(0, 200));
    // The group knows where its parts went.
    QVERIFY(arrow->sceneBoundingRect().contains(moved.p2() - QPointF(2, 2)));

    std::unique_ptr<Action> undo = session.takeAction();
    QVERIFY(undo != nullptr);
    undo->undo();
    QCOMPARE(Attachments::sceneLine(connector), QLineF(100, 30, 300, 30));
    QCOMPARE(label->pos(), labelStart);
    undo->redo();
    QCOMPARE(Attachments::sceneLine(connector), moved);
  }

  void openingAPictureLocksItUnderADrawingLayer() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));

    QVERIFY(canvas.hasPage());
    QCOMPARE(canvas.scene()->sceneRect(), QRectF(0, 0, 400, 300));
    QCOMPARE(canvas.layerManager()->layerCount(), 2);
    QCOMPARE(canvas.layerManager()->activeLayer()->name(), QString("Drawing"));
    QVERIFY(canvas.suggestedSavePath().endsWith("photo.fspd"));

    // Dragging over the photo with the selection tool leaves it in place.
    canvas.setShape("Selection");
    drag(canvas, QPointF(200, 200), QPointF(260, 240));
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).first()->pos(),
             QPointF(0, 0));
  }

  void areaCommandsEditThePhotoAndUndo() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    const QImage original = photoPixels(canvas);

    canvas.setArea(rectPath(QRectF(50, 50, 100, 100)));
    canvas.runAreaCommand(RegionBar::Command::CutOut);
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).size(), 2);
    QCOMPARE(photoPixels(canvas).pixelColor(100, 100).alpha(), 0);
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas)
                 .last()
                 ->pixmap()
                 .toImage()
                 .pixelColor(50, 50),
             QColor(Qt::red));
    canvas.undoLastAction();
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).size(), 1);
    QCOMPARE(photoPixels(canvas), original);

    // Across the square's edge, so pixelating visibly mixes red and white.
    canvas.setArea(rectPath(QRectF(125, 60, 60, 60)));
    canvas.runAreaCommand(RegionBar::Command::Pixelate);
    QVERIFY(photoPixels(canvas) != original);
    canvas.undoLastAction();
    QCOMPARE(photoPixels(canvas), original);

    canvas.setArea(rectPath(QRectF(50, 50, 200, 150)));
    canvas.runAreaCommand(RegionBar::Command::Crop);
    QCOMPARE(canvas.scene()->sceneRect().size(), QSizeF(200, 150));
    canvas.copyAsImage(); // the whole page, at its own resolution
    QCOMPARE(QApplication::clipboard()->image().size(), QSize(200, 150));
    canvas.undoLastAction();
    QCOMPARE(canvas.scene()->sceneRect().size(), QSizeF(400, 300));
    QCOMPARE(photoPixels(canvas).size(), QSize(400, 300));
  }

  void insertedPictureFitsThePageAndCanBeUndone() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));

    QImage large(1600, 1600, QImage::Format_RGB32);
    large.fill(Qt::blue);
    QGraphicsPixmapItem *inserted =
        canvas.insertImage(large, QPointF(200, 150), "logo");
    QVERIFY(inserted);
    QVERIFY(inserted->isSelected());
    QVERIFY(QRectF(0, 0, 400, 300).contains(inserted->sceneBoundingRect()));
    // Scaled for display; the pixels are all still there.
    QCOMPARE(inserted->pixmap().size(), QSize(1600, 1600));

    canvas.undoLastAction();
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).size(), 1);
  }

  void arrowFollowsABoxNudgedOnTheCanvas() {
    Canvas canvas;
    show(canvas);
    // (Away from (0,0): QTest reads a null position as "the middle".)
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(200, 160));
    drag(canvas, QPointF(400, 100), QPointF(500, 160));
    canvas.setArrowTool();
    drag(canvas, QPointF(150, 130), QPointF(450, 130));

    const auto boxes = itemsOfType<QGraphicsRectItem>(canvas);
    const auto arrows = itemsOfType<QGraphicsItemGroup>(canvas);
    QCOMPARE(boxes.size(), 2);
    QCOMPARE(arrows.size(), 1);
    const auto ends = [&] {
      return Attachments::sceneLine(Attachments::asConnector(arrows.first()));
    };
    const QLineF before = ends();
    QVERIFY(before.x1() > 195 && before.x2() < 405); // edge to edge

    // A held arrow key: far enough that the arrow no longer touches the box
    // where it was, and one undo step.
    canvas.setShape("Selection");
    boxes.last()->setSelected(true);
    for (int i = 0; i < 20; ++i) {
      QKeyEvent press(QEvent::KeyPress, Qt::Key_Down, Qt::ShiftModifier,
                      QString(), i > 0);
      QApplication::sendEvent(&canvas, &press);
    }
    QVERIFY(ends().y2() > before.y2() + 40);
    canvas.undoLastAction();
    QVERIFY(near(ends().p1(), before.p1()));
    QVERIFY(near(ends().p2(), before.p2()));
  }

  void renamedSymbolSurvivesSaveCopyAndUndo() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    canvas.placeElement("app_server");
    auto symbols = itemsOfType<ArchitectureElementItem>(canvas);
    QCOMPARE(symbols.size(), 1);
    const QString typeName = symbols.first()->label();

    canvas.renameElement(symbols.first(), "  Billing API ");
    QCOMPARE(symbols.first()->label(), QString("Billing API"));
    canvas.undoLastAction();
    QCOMPARE(symbols.first()->label(), typeName);
    canvas.redoLastAction();

    canvas.setShape("Selection");
    symbols.first()->setSelected(true);
    canvas.duplicateSelectedItems();
    symbols = itemsOfType<ArchitectureElementItem>(canvas);
    QCOMPARE(symbols.size(), 2);
    QCOMPARE(symbols.last()->label(), QString("Billing API"));

    const QString path = dir.filePath("diagram.fspd");
    QVERIFY(canvas.saveProjectTo(path, false));
    Canvas reopened;
    show(reopened);
    QVERIFY(reopened.loadProjectFile(path, false));
    const auto loaded = itemsOfType<ArchitectureElementItem>(reopened);
    QCOMPARE(loaded.size(), 2);
    QCOMPARE(loaded.first()->label(), QString("Billing API"));
  }

  void switchingToolsDropsTheArea() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    const QImage original = photoPixels(canvas);
    canvas.setAreaTool();
    canvas.setArea(rectPath(QRectF(60, 60, 60, 60)));
    canvas.setPenTool();
    QVERIFY(!canvas.hasArea());
    canvas.deleteSelectedItems(); // must not reach into the photo
    QCOMPARE(photoPixels(canvas), original);
  }

  void croppingRemovesAPictureLeftOutside() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    QImage small(40, 40, QImage::Format_RGB32);
    small.fill(Qt::blue);
    QVERIFY(canvas.insertImage(small, QPointF(30, 30), "corner"));

    canvas.setArea(rectPath(QRectF(200, 150, 150, 130)));
    canvas.runAreaCommand(RegionBar::Command::Crop);
    int shown = 0;
    for (QGraphicsItem *item : canvas.scene()->items())
      shown += dynamic_cast<QGraphicsPixmapItem *>(item) != nullptr;
    QCOMPARE(shown, 1);
    canvas.undoLastAction();
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).size(), 2);
  }

  void croppingAndPixelatingReachIntoGroups() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    QGraphicsPixmapItem *grouped = insertGrouped(canvas, QPointF(200, 150));
    QVERIFY(grouped->parentItem());
    const QImage before = grouped->pixmap().toImage();

    canvas.setArea(rectPath(grouped->sceneBoundingRect()));
    canvas.runAreaCommand(RegionBar::Command::Pixelate);
    QVERIFY(grouped->pixmap().toImage() != before);
    canvas.undoLastAction();
    QCOMPARE(grouped->pixmap().toImage(), before);

    // Keep only the left half of the grouped picture.
    const QRectF bounds = grouped->sceneBoundingRect();
    canvas.setArea(rectPath(QRectF(0, 0, bounds.center().x(), 300)));
    canvas.runAreaCommand(RegionBar::Command::Crop);
    QVERIFY(grouped->pixmap().width() <= 51);
    canvas.undoLastAction();
    QCOMPARE(grouped->pixmap().toImage(), before);
    QCOMPARE(grouped->offset(), QPointF());
  }

  void croppingRemovesPaintedPixelsOutside() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(400, 300, Qt::white);
    canvas.layerManager()->createLayer("Paint", Layer::Type::Raster);
    canvas.layerManager()->setActiveLayer(canvas.layerManager()->layerCount() -
                                          1);
    canvas.setPenTool();
    drag(canvas, QPointF(50, 50), QPointF(350, 50));
    const auto painted = itemsOfType<RasterLayerItem>(canvas);
    QCOMPARE(painted.size(), 1);
    const QRect before = painted.first()->surface().opaqueBounds();
    QVERIFY(before.width() > 290);

    canvas.setArea(rectPath(QRectF(0, 0, 200, 300)));
    canvas.runAreaCommand(RegionBar::Command::Crop);
    QVERIFY(painted.first()->surface().opaqueBounds().right() <= 201);
    canvas.undoLastAction();
    QCOMPARE(painted.first()->surface().opaqueBounds(), before);
  }

  void redoingACutOutKeepsTheStackingOrder() {
    Canvas canvas;
    show(canvas);
    QImage picture(400, 300, QImage::Format_RGB32);
    picture.fill(Qt::red);
    QVERIFY(canvas.insertImage(picture, QPointF(), "page"));
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(60, 60), QPointF(160, 160));
    canvas.setArea(rectPath(QRectF(40, 40, 160, 160)));
    canvas.runAreaCommand(RegionBar::Command::CutOut);

    const auto box = [&] {
      return itemsOfType<QGraphicsRectItem>(canvas).first();
    };
    const auto pieceBelowBox = [&] {
      return itemsOfType<QGraphicsPixmapItem>(canvas).last()->zValue() <
             box()->zValue();
    };
    QVERIFY(pieceBelowBox());
    canvas.undoLastAction();
    canvas.redoLastAction();
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).size(), 2);
    QVERIFY(pieceBelowBox());
  }

  void draggingACutPartAgainOnlyMovesIt() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    canvas.setAreaTool();
    drag(canvas, QPointF(60, 60), QPointF(120, 120));
    drag(canvas, QPointF(90, 90), QPointF(150, 150));
    drag(canvas, QPointF(150, 150), QPointF(200, 200));
    const auto pictures = itemsOfType<QGraphicsPixmapItem>(canvas);
    QCOMPARE(pictures.size(), 2);
    for (const QGraphicsPixmapItem *picture : pictures)
      QVERIFY(opaquePixels(picture) > 0);
    const QPointF moved = pictures.last()->pos();
    canvas.undoLastAction();
    QVERIFY(pictures.last()->pos() != moved);
  }

  void arrowStaysOutsideABoxMovedTowardsIt() {
    Canvas canvas;
    show(canvas);
    drawTwoBoxes(canvas);
    canvas.setShape("Selection");
    // By its right edge, 60 to the left: over where the arrow ended.
    drag(canvas, QPointF(500, 150), QPointF(440, 150));
    const auto boxes = itemsOfType<QGraphicsRectItem>(canvas);
    const qreal edge = boxes.last()->sceneBoundingRect().left();
    QVERIFY(edge < 360);
    QVERIFY(std::abs(arrowLine(canvas).x2() - edge) < 3);
  }

  void lockedArrowStaysPut() {
    Canvas canvas;
    show(canvas);
    drawTwoBoxes(canvas);
    canvas.setShape("Selection");
    itemsOfType<QGraphicsItemGroup>(canvas).first()->setSelected(true);
    canvas.lockSelectedItems();
    const QLineF before = arrowLine(canvas);
    drag(canvas, QPointF(500, 150), QPointF(500, 320));
    QVERIFY(itemsOfType<QGraphicsRectItem>(canvas).last()->pos().y() > 100);
    QCOMPARE(arrowLine(canvas), before);
  }

  void labelStaysWithItsBox() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(600, 400, Qt::white);
    canvas.setPenColor(Qt::black);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(300, 200));
    canvas.setShape("Selection");
    doubleClick(canvas, QPointF(100, 150));
    LatexTextItem *label = finishTyping(canvas, "Hello");
    QVERIFY(label);
    QGraphicsRectItem *box = itemsOfType<QGraphicsRectItem>(canvas).first();
    const auto centre = [&] {
      return label->mapToScene(label->visibleCentre());
    };
    QVERIFY(near(centre(), QPointF(200, 150)));

    // "Same as line colour" on a box without a fill changes nothing.
    canvas.scene()->clearSelection();
    box->setSelected(true);
    canvas.setShapeFillColor(QColor());
    QCOMPARE(label->textColor(), QColor(Qt::black));

    // A bigger size grows it about its middle.
    canvas.scene()->clearSelection();
    label->setSelected(true);
    canvas.setTextSize(48);
    QVERIFY(near(centre(), QPointF(200, 150)));

    // Rewording a label that was put off centre leaves it there, and undo
    // restores the place with the words.
    label->setPos(label->pos() + QPointF(20, 10));
    const QPointF placed = label->pos();
    canvas.scene()->clearSelection();
    doubleClick(canvas, label->mapToScene(label->visibleCentre()));
    QVERIFY(finishTyping(canvas, "Help"));
    QVERIFY(near(centre(), QPointF(220, 160)));
    canvas.undoLastAction();
    QCOMPARE(label->text(), QString("Hello"));
    QVERIFY(near(label->pos(), placed));
  }

  // "I put text in a rectangle and couldn't drag an arrow from it."
  void arrowStartsWhereItWasDragged() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(360, 240));
    canvas.setArrowTool();
    // Just inside the right edge: it stays at that height.
    drag(canvas, QPointF(354, 130), QPointF(600, 180));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(360, 130), 3));
  }

  void arrowFromTheMiddleRunsFromTheEdge() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(360, 240));
    canvas.setArrowTool();
    drag(canvas, QPointF(230, 170), QPointF(600, 170));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(360, 170), 3));
  }

  void ctrlPlacesAnArrowFreely() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(360, 240));
    canvas.setArrowTool();
    drag(canvas, QPointF(230, 170), QPointF(600, 180), Qt::ControlModifier);
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(230, 170), 2));
    // It is still on the box, so it travels with it, from the same spot.
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(100, 200), QPointF(100, 260));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(230, 230), 3));
  }

  void arrowInsideAFrameIsNotPulledToIt() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(50, 50), QPointF(500, 350));
    drag(canvas, QPointF(350, 100), QPointF(450, 160));
    canvas.setArrowTool();
    drag(canvas, QPointF(150, 250), QPointF(600, 300));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(150, 250), 2));
  }

  void chosenAttachmentPointSurvivesAResize() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(200, 200));
    canvas.setArrowTool();
    drag(canvas, QPointF(200, 120), QPointF(450, 120));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(100, 180), QPointF(100, 240));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(200, 180), 3));
  }

  void arrowEndsCanBeDraggedOffAndBackOn() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(200, 200));
    drag(canvas, QPointF(400, 100), QPointF(500, 200));
    canvas.setArrowTool();
    drag(canvas, QPointF(150, 150), QPointF(450, 150));
    const QLineF drawn = arrowLine(canvas);

    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(300, 150), QPointF(300, 150)); // select the arrow
    QVERIFY(itemsOfType<QGraphicsItemGroup>(canvas).first()->isSelected());

    // Pull the start off its box into empty space.
    drag(canvas, drawn.p1(), QPointF(150, 320));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(150, 320), 2));
    QCOMPARE(itemsOfType<QGraphicsRectItem>(canvas).first()->pos(), QPointF());
    // The head stays on the second box, now facing the new start.
    QVERIFY(arrowLine(canvas).y2() > 160);

    canvas.undoLastAction();
    QVERIFY(near(arrowLine(canvas).p1(), drawn.p1()));
    QVERIFY(near(arrowLine(canvas).p2(), drawn.p2()));
    canvas.redoLastAction();
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(150, 320), 2));

    // Put it back on the box: it holds again and follows a move.
    drag(canvas, arrowLine(canvas).p1(), QPointF(150, 150));
    QVERIFY(std::abs(arrowLine(canvas).x1() - 200) < 3);
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(100, 120), QPointF(100, 220));
    QVERIFY(arrowLine(canvas).y1() > 200);
  }

  void draggingAnArrowEndCanBeCancelled() {
    Canvas canvas;
    show(canvas);
    canvas.setArrowTool();
    drag(canvas, QPointF(100, 100), QPointF(300, 100));
    canvas.setShape("Selection");
    drag(canvas, QPointF(200, 100), QPointF(200, 100));
    const QLineF before = arrowLine(canvas);
    QTest::mousePress(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(before.p2()));
    QMouseEvent move(QEvent::MouseMove, canvas.mapFromScene(QPointF(300, 300)),
                     canvas.viewport()->mapToGlobal(QPointF(300, 300)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &move);
    QVERIFY(arrowLine(canvas).y2() > 250);
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                        canvas.mapFromScene(QPointF(300, 300)));
    QVERIFY(near(arrowLine(canvas).p2(), before.p2()));
  }

  void draggingInsideAFrameSelectsItsContents() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(50, 50), QPointF(500, 350));
    drag(canvas, QPointF(100, 100), QPointF(160, 160));
    drag(canvas, QPointF(200, 100), QPointF(260, 160));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();

    drag(canvas, QPointF(80, 80), QPointF(300, 200));
    const auto boxes = itemsOfType<QGraphicsRectItem>(canvas);
    QVERIFY(!boxes.at(0)->isSelected());
    QVERIFY(boxes.at(1)->isSelected() && boxes.at(2)->isSelected());
    QCOMPARE(boxes.at(0)->pos(), QPointF());

    // A click on the empty inside still picks the frame, and then it moves.
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(400, 300), QPointF(400, 300));
    QVERIFY(boxes.at(0)->isSelected());
    drag(canvas, QPointF(400, 300), QPointF(420, 300));
    QVERIFY(boxes.at(0)->pos().x() > 15);
  }

  void pixelatingHidesWritingOnTopOfAPhoto() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    canvas.setPenColor(Qt::black);
    canvas.setShape("Line");
    drag(canvas, QPointF(200, 100), QPointF(380, 100));
    const QRectF area(190, 60, 200, 80);
    const QImage before = snapshot(canvas, area);
    canvas.setArea(rectPath(area));
    canvas.runAreaCommand(RegionBar::Command::Pixelate);
    const QImage after = snapshot(canvas, area);
    // The thin black line is smeared into the white around it.
    QVERIFY(QColor(before.pixel(100, 40)).lightness() < 30);
    QVERIFY(QColor(after.pixel(100, 40)).lightness() > 100);
    canvas.undoLastAction();
    QCOMPARE(snapshot(canvas, area), before);
    canvas.redoLastAction();
    QCOMPARE(snapshot(canvas, area), after);
  }

  void groupingUndoRedoLeavesOnlyTheGroup() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(600, 400, Qt::white);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(300, 200));
    drag(canvas, QPointF(350, 100), QPointF(450, 200));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    doubleClick(canvas, QPointF(100, 150));
    QVERIFY(finishTyping(canvas, "Box"));
    canvas.selectAll();
    canvas.groupSelectedItems();
    canvas.undoLastAction();
    canvas.redoLastAction();

    const auto selected = canvas.scene()->selectedItems();
    for (QGraphicsItem *item : selected)
      QVERIFY(!item->parentItem() || item->type() == TransformHandleItem::Type);
    QCOMPARE(itemsOfType<QGraphicsItemGroup>(canvas).size(), 1);
    int objects = 0;
    Layer *layer = canvas.layerManager()->activeLayer();
    objects = layer->items().size();
    QCOMPARE(objects, 1);
    // No hidden editor inflates the group.
    const QRectF bounds =
        itemsOfType<QGraphicsItemGroup>(canvas).first()->sceneBoundingRect();
    QVERIFY(bounds.width() < 360 && bounds.height() < 110);

    canvas.deleteSelectedItems();
    QCOMPARE(layer->items().size(), 0);
    canvas.undoLastAction();
    QCOMPARE(layer->items().size(), 1);
    const auto restored = canvas.scene()->selectedItems();
    for (QGraphicsItem *item : restored)
      QVERIFY(!item->parentItem() || item->type() == TransformHandleItem::Type);
  }

  void aLabelGoesWhereItsShapeGoes() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(800, 500, Qt::white);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(300, 200));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    doubleClick(canvas, QPointF(100, 150));
    LatexTextItem *label = finishTyping(canvas, "Box");
    QVERIFY(label);
    Layer *layer = canvas.layerManager()->activeLayer();
    const auto count = [&] { return int(layer->items().size()); };
    const auto box = [&] {
      return itemsOfType<QGraphicsRectItem>(canvas).first();
    };
    const auto centred = [&] {
      return near(label->mapToScene(label->visibleCentre()),
                  box()->sceneBoundingRect().center(), 3);
    };

    // Dragging by the words drags the box.
    canvas.scene()->clearSelection();
    const QPointF words = label->mapToScene(label->visibleCentre());
    drag(canvas, words, words + QPointF(60, 80));
    QVERIFY(near(box()->pos(), QPointF(60, 80), 2));
    QVERIFY(centred());

    canvas.scene()->clearSelection();
    box()->setSelected(true);
    canvas.duplicateSelectedItems();
    QCOMPARE(count(), 4);
    canvas.undoLastAction();
    canvas.scene()->clearSelection();
    box()->setSelected(true);
    canvas.copySelectedItems();
    canvas.pasteItems();
    QCOMPARE(count(), 4);
    canvas.undoLastAction();

    canvas.scene()->clearSelection();
    box()->setSelected(true);
    canvas.sendToBack();
    canvas.bringToFront();
    QVERIFY(label->zValue() > box()->zValue());

    canvas.scene()->clearSelection();
    box()->setSelected(true);
    canvas.setTextSize(32);
    QCOMPARE(label->font().pointSize(), 32);

    canvas.scene()->clearSelection();
    box()->setSelected(true);
    canvas.toggleFilledShapes();
    QVERIFY(box()->brush().style() != Qt::NoBrush);
    canvas.toggleFilledShapes();
    QVERIFY(box()->brush().style() == Qt::NoBrush);

    canvas.scene()->clearSelection();
    box()->setSelected(true);
    canvas.deleteSelectedItems();
    QCOMPARE(count(), 0);
    canvas.undoLastAction();
    QCOMPARE(count(), 2);
  }

  void aGroupedLabelCanBeReworded() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(600, 400, Qt::white);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(300, 200));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    doubleClick(canvas, QPointF(100, 150));
    LatexTextItem *label = finishTyping(canvas, "Old");
    QVERIFY(label);
    canvas.selectAll();
    canvas.groupSelectedItems();
    canvas.scene()->clearSelection();
    doubleClick(canvas, label->mapToScene(label->visibleCentre()));
    QVERIFY(label->isEditing());
    for (QGraphicsItem *child : label->childItems())
      if (auto *proxy = dynamic_cast<QGraphicsProxyWidget *>(child))
        qobject_cast<QTextEdit *>(proxy->widget())->setPlainText("New");
    label->finishEditing();
    QCOMPARE(label->text(), QString("New"));
    canvas.undoLastAction();
    QCOMPARE(label->text(), QString("Old"));
  }

  void erasingAnAreaOfAPaintLayerSparesThePhoto() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    const QImage photo = photoPixels(canvas);
    canvas.layerManager()->createLayer("Paint", Layer::Type::Raster);
    canvas.layerManager()->setActiveLayer(canvas.layerManager()->layerCount() -
                                          1);
    canvas.setPenColor(Qt::black);
    canvas.setPenTool();
    drag(canvas, QPointF(200, 100), QPointF(380, 100));
    RasterLayerItem *paint = itemsOfType<RasterLayerItem>(canvas).first();
    const QRect painted = paint->surface().opaqueBounds();

    canvas.setArea(rectPath(QRectF(280, 80, 60, 40)));
    canvas.runAreaCommand(RegionBar::Command::Erase);
    QCOMPARE(photoPixels(canvas), photo);
    QCOMPARE(qAlpha(paint->surface().pixel(QPoint(300, 100))), 0);
    QVERIFY(qAlpha(paint->surface().pixel(QPoint(220, 100))) > 0);
    canvas.undoLastAction();
    QCOMPARE(paint->surface().opaqueBounds(), painted);
    QVERIFY(qAlpha(paint->surface().pixel(QPoint(300, 100))) > 0);

    // Cutting out takes the paint, as an object, and leaves the photo.
    canvas.setArea(rectPath(QRectF(280, 80, 60, 40)));
    canvas.runAreaCommand(RegionBar::Command::CutOut);
    QCOMPARE(photoPixels(canvas), photo);
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas).size(), 2);
    QCOMPARE(qAlpha(paint->surface().pixel(QPoint(300, 100))), 0);
  }

  void resizingKeepsOutlinesTheirWidth() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(200, 160));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    QGraphicsRectItem *box = itemsOfType<QGraphicsRectItem>(canvas).first();
    box->setSelected(true);
    const QRectF before = box->sceneBoundingRect();
    drag(canvas, before.bottomRight(),
         before.bottomRight() + QPointF(100, 120));
    QVERIFY(box->transform().isIdentity());
    QVERIFY(near(box->sceneBoundingRect().bottomRight(),
                 before.bottomRight() + QPointF(100, 120), 2));
    QVERIFY(near(box->sceneBoundingRect().topLeft(), before.topLeft(), 0.5));
    canvas.undoLastAction();
    QCOMPARE(box->sceneBoundingRect(), before);
    canvas.redoLastAction();
    QVERIFY(box->sceneBoundingRect().width() > before.width() + 90);
  }

  void severalObjectsShareOneBox() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(160, 160));
    drag(canvas, QPointF(240, 100), QPointF(300, 160));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(60, 60), QPointF(340, 200));
    const auto boxes = itemsOfType<QGraphicsRectItem>(canvas);
    QVERIFY(boxes.at(0)->isSelected() && boxes.at(1)->isSelected());
    int handles = 0;
    for (QGraphicsItem *item : canvas.scene()->items())
      handles += item->type() == TransformHandleItem::Type;
    QCOMPARE(handles, 1);

    // Stretching the box by its corner scales the arrangement as a whole.
    const QRectF all =
        boxes.at(0)->sceneBoundingRect() | boxes.at(1)->sceneBoundingRect();
    drag(canvas, all.bottomRight(), all.bottomRight() + QPointF(200, 60));
    QVERIFY(near(boxes.at(0)->sceneBoundingRect().topLeft(), all.topLeft(), 2));
    QVERIFY(near(boxes.at(1)->sceneBoundingRect().bottomRight(),
                 all.bottomRight() + QPointF(200, 60), 3));
    QVERIFY(boxes.at(0)->sceneBoundingRect().right() <
            boxes.at(1)->sceneBoundingRect().left());
    canvas.undoLastAction();
    QCOMPARE(boxes.at(0)->sceneBoundingRect() |
                 boxes.at(1)->sceneBoundingRect(),
             all);

    // A drag between them, inside the box, moves both.
    drag(canvas, QPointF(200, 130), QPointF(200, 230));
    QVERIFY(boxes.at(0)->pos().y() > 95 && boxes.at(1)->pos().y() > 95);
  }

  void theBucketFillsAColourAreaOfAPhoto() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    const QImage photo = photoPixels(canvas);
    canvas.setFillBrush(QBrush(Qt::magenta));
    canvas.setFillTool();
    const auto clickAt = [&canvas](const QPointF &at) {
      QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                        canvas.mapFromScene(at));
    };

    clickAt(QPointF(20, 20));
    const QImage filled = photoPixels(canvas);
    QCOMPARE(filled.pixelColor(20, 20), QColor(Qt::magenta));
    QVERIFY(filled != photo);
    canvas.undoLastAction();
    QCOMPARE(photoPixels(canvas), photo);

    // With a paint layer active the colour goes there; the photo is kept.
    canvas.layerManager()->createLayer("Paint", Layer::Type::Raster);
    canvas.layerManager()->setActiveLayer(canvas.layerManager()->layerCount() -
                                          1);
    clickAt(QPointF(20, 20));
    QCOMPARE(photoPixels(canvas), photo);
    QCOMPARE(itemsOfType<RasterLayerItem>(canvas).size(), 1);
    RasterLayerItem *paint = itemsOfType<RasterLayerItem>(canvas).first();
    QCOMPARE(QColor(paint->surface().pixel(QPoint(20, 20))),
             QColor(Qt::magenta));
    canvas.undoLastAction();
    QVERIFY(itemsOfType<RasterLayerItem>(canvas).isEmpty());
  }

  void bucketStylesStayInsideTheClickedRegion() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    const QImage before = photoPixels(canvas);
    canvas.setFillTool();
    canvas.setPenColor(QColor(30, 60, 90));
    canvas.setFillStyle(Qt::LinearGradientPattern);
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(90, 90)));
    const QImage after = photoPixels(canvas);
    // The full ramp fits into the red square, away from the image origin.
    QVERIFY(after.pixelColor(145, 145).blue() -
                after.pixelColor(55, 55).blue() > 50);
    QCOMPARE(after.pixelColor(49, 90), QColor(Qt::white));
    canvas.undoLastAction();
    QCOMPARE(photoPixels(canvas), before);

    canvas.setFillStyle(Qt::Dense4Pattern);
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(20, 20)));
    const QImage pattern = photoPixels(canvas);
    QVERIFY(pattern.pixelColor(20, 20) != pattern.pixelColor(21, 20));
    QCOMPARE(pattern.pixelColor(90, 90), QColor(Qt::red));
  }

  void theWholePictureCanBeTurnedAndMirrored() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    const QRectF page = canvas.scene()->sceneRect();
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(10, 20), QPointF(60, 40));
    const QImage before = snapshot(canvas, page);

    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    canvas.rotatePage(1);
    const QRectF turned = canvas.scene()->sceneRect();
    QCOMPARE(turned.size(), page.size().transposed());
    const QImage after = snapshot(canvas, turned);
    // What was at (x, y) is now at (height - 1 - y, x).
    for (const QPoint &p : {QPoint(30, 100), QPoint(200, 150), QPoint(5, 5)})
      QCOMPARE(after.pixelColor(before.height() - 1 - p.y(), p.x()),
               before.pixelColor(p));
    canvas.undoLastAction();
    QCOMPARE(canvas.scene()->sceneRect(), page);
    QCOMPARE(snapshot(canvas, page), before);

    canvas.flipSelectionHorizontally();
    QCOMPARE(canvas.scene()->sceneRect(), page);
    const QImage mirrored = snapshot(canvas, page);
    QCOMPARE(mirrored.pixelColor(before.width() - 1 - 200, 150),
             before.pixelColor(200, 150));
    canvas.undoLastAction();
    QCOMPARE(snapshot(canvas, page), before);
  }

  void anArrowCanBeLabelled() {
    Canvas canvas;
    show(canvas);
    drawTwoBoxes(canvas);
    canvas.setShape("Arrow");
    drag(canvas, QPointF(160, 130), QPointF(340, 130));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    const QLineF line = arrowLine(canvas);
    doubleClick(canvas, line.pointAt(0.5));
    finishTyping(canvas, "yes");
    const auto labels = itemsOfType<LatexTextItem>(canvas);
    QCOMPARE(labels.size(), 1);
    LatexTextItem *label = labels.first();
    const auto middleOf = [](LatexTextItem *item) {
      return item->mapToScene(item->visibleCentre());
    };
    QVERIFY(qAbs(middleOf(label).x() - line.pointAt(0.5).x()) < 4);
    QVERIFY(label->sceneBoundingRect().bottom() < line.pointAt(0.5).y() + 2);

    // Double-clicking again rewrites it rather than adding a second one.
    canvas.scene()->clearSelection();
    doubleClick(canvas, arrowLine(canvas).pointAt(0.4));
    finishTyping(canvas, "no");
    QCOMPARE(itemsOfType<LatexTextItem>(canvas).size(), 1);
    QCOMPARE(label->text(), QString("no"));

    // It follows the arrow when a box at one end moves.
    canvas.scene()->clearSelection();
    QGraphicsRectItem *right = itemsOfType<QGraphicsRectItem>(canvas).at(0);
    for (QGraphicsRectItem *box : itemsOfType<QGraphicsRectItem>(canvas))
      if (box->sceneBoundingRect().left() > right->sceneBoundingRect().left())
        right = box;
    const QRectF at = right->sceneBoundingRect();
    drag(canvas, QPointF(at.center().x(), at.top()),
         QPointF(at.center().x(), at.top() + 160));
    QVERIFY(right->sceneBoundingRect().top() > at.top() + 100);
    // The arrow turned: the text stays at its middle and clear of it.
    const QLineF turned = arrowLine(canvas);
    const QPointF from = middleOf(label) - turned.pointAt(0.5);
    const QPointF along = (turned.p2() - turned.p1()) / turned.length();
    QVERIFY(qAbs(QPointF::dotProduct(from, along)) < 6);
    const qreal across =
        qAbs(QPointF::dotProduct(from, QPointF(-along.y(), along.x())));
    QVERIFY(across > 8 && across < 60);

    // It is still the arrow's label after saving and reopening.
    QTemporaryDir dir;
    const QString file = dir.filePath("diagram.fspd");
    QVERIFY(canvas.saveProjectTo(file, false));
    QVERIFY(canvas.loadProjectFile(file));
    canvas.setShape("Selection");
    QCOMPARE(itemsOfType<LatexTextItem>(canvas).size(), 1);
    label = itemsOfType<LatexTextItem>(canvas).first();

    // Copies and deletion take the text with the arrow.
    canvas.scene()->clearSelection();
    for (QGraphicsItem *item : canvas.scene()->items())
      if (item->type() == QGraphicsItemGroup::Type)
        item->setSelected(true);
    canvas.deleteSelectedItems();
    QVERIFY(itemsOfType<LatexTextItem>(canvas).isEmpty());
  }

  void aLongLabelWrapsInsideItsBox() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(240, 220));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    doubleClick(canvas, QPointF(170, 160));
    finishTyping(canvas, "Customer account verification service");
    LatexTextItem *label = itemsOfType<LatexTextItem>(canvas).first();
    QGraphicsRectItem *box = itemsOfType<QGraphicsRectItem>(canvas).first();
    const qreal wrapped = label->boundingRect().width();
    // As wide as the box, unless one word alone is wider than that (fonts
    // differ between systems, and a word is never broken).
    const QFontMetricsF metrics(label->font());
    const qreal longest = metrics.horizontalAdvance("verification");
    QVERIFY2(wrapped < qMax(box->rect().width() + 12, longest + 32),
             qPrintable(QString("label %1, box %2, longest word %3")
                            .arg(wrapped)
                            .arg(box->rect().width())
                            .arg(longest)));
    QVERIFY(wrapped < metrics.horizontalAdvance(label->text()));
    QVERIFY(label->boundingRect().height() > 60); // on several lines

    // A wider box lets the lines run longer, in the same undo step.
    canvas.scene()->clearSelection();
    box->setSelected(true);
    const QRectF at = box->sceneBoundingRect();
    drag(canvas, QPointF(at.right(), at.center().y()),
         QPointF(at.right() + 220, at.center().y()));
    QVERIFY(label->boundingRect().width() > wrapped + 40);
    QVERIFY(near(label->mapToScene(label->visibleCentre()),
                 box->sceneBoundingRect().center(), 4));
    canvas.undoLastAction();
    QCOMPARE(label->boundingRect().width(), wrapped);
  }

  void boxesCanBeLinedUpAndSpacedEvenly() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(160, 160));
    drag(canvas, QPointF(190, 130), QPointF(250, 190));
    drag(canvas, QPointF(400, 90), QPointF(460, 150));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    QList<QGraphicsRectItem *> boxes = itemsOfType<QGraphicsRectItem>(canvas);
    std::sort(boxes.begin(), boxes.end(), [](auto *a, auto *b) {
      return a->sceneBoundingRect().left() < b->sceneBoundingRect().left();
    });
    // A label comes along with its box even when both are selected.
    doubleClick(canvas, boxes.at(1)->sceneBoundingRect().center());
    finishTyping(canvas, "b");
    LatexTextItem *label = itemsOfType<LatexTextItem>(canvas).first();
    for (QGraphicsRectItem *box : boxes)
      box->setSelected(true);
    label->setSelected(true);

    canvas.alignSelection(AlignmentMode::Top);
    for (QGraphicsRectItem *box : boxes)
      QCOMPARE(box->sceneBoundingRect().top(),
               boxes.at(2)->sceneBoundingRect().top());
    QVERIFY(near(label->mapToScene(label->visibleCentre()),
                 boxes.at(1)->sceneBoundingRect().center(), 2));
    canvas.alignSelection(AlignmentMode::DistributeAcross);
    const auto gap = [&boxes](int i) {
      return boxes.at(i + 1)->sceneBoundingRect().left() -
             boxes.at(i)->sceneBoundingRect().right();
    };
    QVERIFY(qAbs(gap(0) - gap(1)) < 0.5);
    canvas.undoLastAction();
    canvas.undoLastAction();
    QVERIFY(boxes.at(0)->sceneBoundingRect().top() !=
            boxes.at(1)->sceneBoundingRect().top());
  }

  void theOpacitySliderFadesASelectedPicture() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(writePhoto(dir)));
    QImage red(40, 40, QImage::Format_ARGB32);
    red.fill(Qt::red);
    QGraphicsPixmapItem *overlay = canvas.insertImage(red, QPointF(100, 100));
    QVERIFY(overlay);
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    overlay->setSelected(true);

    canvas.setOpacity(128);
    QVERIFY(qAbs(overlay->opacity() - 128 / 255.0) < 0.001);
    // The layer's own opacity multiplies it instead of replacing it.
    Layer *layer = canvas.layerManager()->findLayerForItem(overlay);
    QVERIFY(layer);
    layer->setOpacity(0.5);
    QVERIFY(qAbs(overlay->opacity() - 0.5 * 128 / 255.0) < 0.001);
    layer->setOpacity(1.0);

    const QString file = dir.filePath("faded.fspd");
    QVERIFY(canvas.saveProjectTo(file, false));
    canvas.undoLastAction();
    QCOMPARE(overlay->opacity(), 1.0);
    QVERIFY(canvas.loadProjectFile(file));
    bool faded = false;
    for (auto *item : itemsOfType<QGraphicsPixmapItem>(canvas))
      faded |= qAbs(item->opacity() - 128 / 255.0) < 0.001;
    QVERIFY(faded);
  }

  void aSelectionWithTextResizesTheSameHoweverTheMouseMoved() {
    const auto resized = [](int moves) {
      Canvas canvas;
      show(canvas);
      canvas.newCanvas(800, 600, Qt::white);
      canvas.setShape("Rectangle");
      drag(canvas, QPointF(100, 100), QPointF(300, 200));
      canvas.setShape("Selection");
      doubleClick(canvas, QPointF(250, 250));
      finishTyping(canvas, "caption");
      canvas.deselectAll();
      canvas.selectAll();
      TransformHandleItem *handles = nullptr;
      for (QGraphicsItem *item : canvas.scene()->items())
        if (item->type() == TransformHandleItem::Type)
          handles = static_cast<TransformHandleItem *>(item);
      const QRectF box = handles->targetRect();
      const QPoint from = canvas.mapFromScene(box.bottomRight());
      const QPoint to = canvas.mapFromScene(
          box.topLeft() + QPointF(box.width(), box.height()) * 0.3);
      QTest::mousePress(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                        from);
      for (int i = 1; i <= moves; ++i) {
        const QPoint p = from + (to - from) * i / moves;
        QMouseEvent move(QEvent::MouseMove, QPointF(p),
                         QPointF(canvas.viewport()->mapToGlobal(p)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas.viewport(), &move);
      }
      QTest::mouseRelease(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                          to);
      return itemsOfType<QGraphicsRectItem>(canvas)
          .first()
          ->sceneBoundingRect();
    };
    const QRectF once = resized(1);
    QVERIFY(once.width() < 150);
    QCOMPARE(resized(30), once);
  }

  void redoingATurnDoesNotTurnAnArrowTwice() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(800, 600, Qt::white);
    canvas.setShape("Rectangle"); // a lone arrow has no turning handle
    drag(canvas, QPointF(150, 120), QPointF(200, 160));
    canvas.setArrowTool();
    drag(canvas, QPointF(300, 200), QPointF(460, 260));
    canvas.setShape("Selection");
    canvas.deselectAll();
    canvas.selectAll();
    TransformHandleItem *handles = nullptr;
    for (QGraphicsItem *item : canvas.scene()->items())
      if (item->type() == TransformHandleItem::Type)
        handles = static_cast<TransformHandleItem *>(item);
    QVERIFY(handles);
    const QRectF box = handles->targetRect();
    const qreal above = 30 / canvas.transform().m11();
    drag(canvas, QPointF(box.center().x(), box.top() - above),
         box.center() + QPointF(box.height() / 2 + 30, 0), Qt::ShiftModifier);
    const QLineF turned = arrowLine(canvas);
    QVERIFY(qAbs(turned.dy()) > qAbs(turned.dx()));
    canvas.undoLastAction();
    canvas.redoLastAction();
    QVERIFY(near(arrowLine(canvas).p1(), turned.p1()));
    QVERIFY(near(arrowLine(canvas).p2(), turned.p2()));
  }

  void cutTakesTheLabelWithItsBox() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(800, 600, Qt::white);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(300, 200));
    canvas.setShape("Selection");
    doubleClick(canvas, QPointF(200, 150));
    finishTyping(canvas, "Server");
    canvas.deselectAll();
    itemsOfType<QGraphicsRectItem>(canvas).first()->setSelected(true);
    canvas.cutSelectedItems();
    QVERIFY(itemsOfType<LatexTextItem>(canvas).isEmpty());
  }

  void paintThatWasTurnedIsStillEditedWhereItShows() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(800, 600, Qt::white);
    Layer *paint =
        canvas.layerManager()->createLayer("Paint", Layer::Type::Raster);
    canvas.layerManager()->setActiveLayer(paint->id());
    canvas.setPenColor(Qt::red);
    canvas.setPenTool();
    drag(canvas, QPointF(100, 100), QPointF(200, 100));
    canvas.rotatePage(1); // the line now runs down, at x = 500
    const QRectF page = canvas.scene()->sceneRect();
    QCOMPARE(snapshot(canvas, page).pixelColor(500, 150), QColor(Qt::red));

    // Dragging a selected part moves it, with no picture anywhere.
    canvas.setShape("Area");
    canvas.setArea(rectPath(QRectF(480, 80, 40, 140)));
    drag(canvas, QPointF(500, 150), QPointF(560, 150));
    const QImage now = snapshot(canvas, page);
    // (The dropped part may sit between pixels, so not exactly red.)
    const auto reddish = [&now](int x, int y) {
      return now.pixelColor(x, y).green() < 80;
    };
    QVERIFY(!reddish(500, 150));
    QVERIFY(reddish(560, 150));
    QVERIFY(reddish(560, 190)); // the same way up as it was
  }

  void fillingTurnedPaintColoursWhereYouClick() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(800, 600, Qt::white);
    Layer *paint =
        canvas.layerManager()->createLayer("Paint", Layer::Type::Raster);
    canvas.layerManager()->setActiveLayer(paint->id());
    canvas.setPenTool();
    drag(canvas, QPointF(100, 100), QPointF(200, 100));
    drag(canvas, QPointF(200, 100), QPointF(200, 200));
    drag(canvas, QPointF(200, 200), QPointF(100, 200));
    drag(canvas, QPointF(100, 200), QPointF(100, 100));
    canvas.rotatePage(1);
    canvas.setFillBrush(QBrush(Qt::blue));
    canvas.setFillTool();
    QTest::mouseClick(canvas.viewport(), Qt::LeftButton, Qt::NoModifier,
                      canvas.mapFromScene(QPointF(450, 150)));
    const QImage now = snapshot(canvas, canvas.scene()->sceneRect());
    QCOMPARE(now.pixelColor(450, 150), QColor(Qt::blue));
    QCOMPARE(now.pixelColor(150, 150), QColor(Qt::white));
  }

  void aPictureNamedForRetinaOpensAtItsFullSize() {
    QTemporaryDir dir;
    QImage image(400, 300, QImage::Format_RGB32);
    image.fill(Qt::white);
    const QString file = dir.filePath("shot@2x.png");
    QVERIFY(image.save(file));
    Canvas canvas;
    show(canvas);
    QVERIFY(canvas.openImageDocument(file));
    QCOMPARE(itemsOfType<QGraphicsPixmapItem>(canvas)
                 .first()
                 ->sceneBoundingRect()
                 .size(),
             QSizeF(400, 300));
  }

  void aDrawingWithoutAPageHasNoEdges() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(20, 20), QPointF(120, 120));
    QApplication::processEvents();
    // What is drawn in the corner can be put in the middle ...
    canvas.centerOn(QPointF(70, 70));
    QApplication::processEvents();
    QVERIFY(near(canvas.mapToScene(canvas.viewport()->rect().center()),
                 QPointF(70, 70), 2));
    // ... and the drawing can go on to the left of it, as far as one likes.
    for (int i = 0; i < 40; ++i) {
      canvas.horizontalScrollBar()->setValue(
          canvas.horizontalScrollBar()->value() - 200);
      QApplication::processEvents();
    }
    const QPointF far = canvas.mapToScene(canvas.viewport()->rect().center());
    QVERIFY2(far.x() < -7000, qPrintable(QString::number(far.x())));
    drag(canvas, far, far + QPointF(80, 60));
    QCOMPARE(itemsOfType<QGraphicsRectItem>(canvas).size(), 2);
    canvas.zoomToFit();
    const QRect view = canvas.viewport()->rect();
    QVERIFY(view.contains(canvas.mapFromScene(far)));
    QVERIFY(view.contains(canvas.mapFromScene(QPointF(120, 120))));
    QVERIFY(canvas.documentRect().contains(far));
  }

  void aPageKeepsItsEdges() {
    Canvas canvas;
    show(canvas);
    canvas.newCanvas(2000, 1500, Qt::white);
    QApplication::processEvents();
    QCOMPARE(canvas.sceneRect(), QRectF(0, 0, 2000, 1500));
    QCOMPARE(canvas.documentRect(), QRectF(0, 0, 2000, 1500));
  }

  void scrollingDoesNotMakeTheViewJump() {
    Canvas canvas;
    show(canvas);
    canvas.centerOn(1000, 800);
    QApplication::processEvents();
    QPointF expected = canvas.mapToScene(QPoint(0, 0));
    for (int i = 0; i < 60; ++i) {
      canvas.horizontalScrollBar()->setValue(
          canvas.horizontalScrollBar()->value() + 70);
      expected += QPointF(70, 0);
      QApplication::processEvents(); // the limits may move here
      QVERIFY2(near(canvas.mapToScene(QPoint(0, 0)), expected, 1.5),
               qPrintable(QString::number(i)));
    }
  }

  void cornersCanBeRounded() {
    QTemporaryDir dir;
    Canvas canvas;
    show(canvas);
    canvas.toggleRoundedCorners();
    QVERIFY(canvas.isRoundedCorners());
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(300, 200));
    drag(canvas, QPointF(400, 100), QPointF(600, 200));
    // Nothing is drawn in the very corner, but the sides are where they were.
    canvas.scene()->clearSelection();
    QImage now = snapshot(canvas, QRectF(90, 90, 520, 120));
    const auto inked = [&now](int x, int y) {
      return now.pixelColor(x - 90, y - 90) != now.pixelColor(110, 60);
    };
    QVERIFY(!inked(101, 101));
    QVERIFY(inked(200, 100));

    // An arrow finds the box as before.
    canvas.setArrowTool();
    drag(canvas, QPointF(200, 150), QPointF(500, 150));
    QVERIFY(near(arrowLine(canvas).p1(), QPointF(300, 150)));

    // With boxes selected, the switch changes them, and undo brings it back.
    canvas.setShape("Selection");
    canvas.selectAll();
    canvas.toggleRoundedCorners();
    QVERIFY(!canvas.isRoundedCorners());
    canvas.scene()->clearSelection();
    now = snapshot(canvas, QRectF(90, 90, 520, 120));
    QVERIFY(inked(100, 100));
    canvas.undoLastAction();
    canvas.scene()->clearSelection();
    now = snapshot(canvas, QRectF(90, 90, 520, 120));
    QVERIFY(!inked(101, 101));

    const QString file = dir.filePath("round.fspd");
    QVERIFY(canvas.saveProjectTo(file, false));
    Canvas other;
    show(other);
    QVERIFY(other.loadProjectFile(file, false));
    QCOMPARE(snapshot(other, QRectF(90, 90, 520, 120)), now);
  }

  void curvedArrowsCanBeDashed() {
    Canvas canvas;
    show(canvas);
    canvas.setStrokeStyle(Qt::DashLine);
    canvas.setCurvedArrowTool();
    drag(canvas, QPointF(100, 300), QPointF(400, 200));
    const auto curves = itemsOfType<QGraphicsPathItem>(canvas);
    QCOMPARE(curves.size(), 1);
    QCOMPARE(curves.first()->pen().style(), Qt::CustomDashLine);
    canvas.setShape("Selection");
    canvas.selectAll();
    canvas.setStrokeStyle(Qt::SolidLine);
    QCOMPARE(curves.first()->pen().style(), Qt::SolidLine);
  }

  void textIsFoundWhereverItIs() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(260, 180));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    doubleClick(canvas, QPointF(180, 140));
    QVERIFY(finishTyping(canvas, "Pay the invoice"));
    canvas.placeElementAt("database", QPointF(4000, 3000));
    canvas.renameElement(canvas.scene()->selectedItems().value(0), "Invoices");
    canvas.scene()->clearSelection();
    canvas.openFind();
    auto *bar = canvas.findChild<SearchBar *>();
    auto *input = canvas.findChild<QLineEdit *>();
    QVERIFY(bar && bar->isVisible() && input);
    const auto sees = [&canvas](const QPointF &at) {
      return canvas.viewport()->rect().contains(canvas.mapFromScene(at));
    };
    input->setText("INVOICE");
    QVERIFY(sees(QPointF(180, 140)));
    QTest::keyClick(input, Qt::Key_Return);
    QVERIFY(sees(QPointF(4000, 3000))); // far outside what was in view
    QVERIFY(!sees(QPointF(180, 140)));
    QTest::keyClick(input, Qt::Key_Return); // round to the first again
    QVERIFY(sees(QPointF(180, 140)));
    QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
    QVERIFY(sees(QPointF(4000, 3000)));
    // Undoing what was found away is no problem.
    canvas.undoLastAction();
    canvas.undoLastAction();
    QTest::keyClick(input, Qt::Key_Return);
    QVERIFY(sees(QPointF(180, 140)));
    QTest::keyClick(input, Qt::Key_Escape);
    QVERIFY(!bar->isVisible());
  }

  void commandsAreFoundByWords() {
    const PaletteCommand align{"Align Items...", "Edit > Arrange", "", {}};
    const PaletteCommand grid{"Snap to Grid", "View", "Shift+G", {}};
    const PaletteCommand show{"Show Grid", "View", "G", {}};
    QVERIFY(CommandPalette::score(align, "ali") > 0);
    QVERIFY(CommandPalette::score(align, "items align") > 0);
    QVERIFY(CommandPalette::score(align, "arrange") > 0);
    QCOMPARE(CommandPalette::score(align, "align grid"), 0);
    QVERIFY(CommandPalette::score(grid, "snap") >
            CommandPalette::score(show, "view"));
    QVERIFY(CommandPalette::score(show, "") > 0);
    const PaletteCommand pen{"Freehand draw", "Tool", "P", {}, "Pen"};
    const PaletteCommand open{"Open...", "File", "Ctrl+O", {}};
    QVERIFY(CommandPalette::score(pen, "pen") >
            CommandPalette::score(open, "pen"));

    bool ran = false;
    CommandPalette palette(
        {align, {"Snap to Grid", "View", "", [&ran]() { ran = true; }}});
    auto *input = palette.findChild<QLineEdit *>();
    QTest::keyClicks(input, "grid");
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(palette.result(), int(QDialog::Accepted));
    palette.chosen()();
    QVERIFY(ran);
  }

  void drawingCanEndWithTheShapeSelected() {
    Canvas canvas;
    show(canvas);
    canvas.setReturnToSelect(true);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(100, 100), QPointF(200, 180));
    QCOMPARE(canvas.scene()->selectedItems().size(), 1);
    // The next drag moves it instead of drawing another.
    drag(canvas, QPointF(125, 100), QPointF(225, 100)); // not by a handle
    QCOMPARE(itemsOfType<QGraphicsRectItem>(canvas).size(), 1);
    QVERIFY(near(itemsOfType<QGraphicsRectItem>(canvas)
                     .first()
                     ->sceneBoundingRect()
                     .center(),
                 QPointF(250, 140), 3));
    canvas.setArrowTool();
    drag(canvas, QPointF(300, 400), QPointF(400, 400));
    QCOMPARE(canvas.scene()->selectedItems().size(), 1);
    // A click that draws nothing leaves the tool alone.
    canvas.setShape("Rectangle");
    canvas.scene()->clearSelection();
    drag(canvas, QPointF(500, 500), QPointF(500, 500));
    drag(canvas, QPointF(500, 500), QPointF(560, 560));
    QCOMPARE(itemsOfType<QGraphicsRectItem>(canvas).size(), 2);
    // Strokes go on as before.
    canvas.setPenTool();
    drag(canvas, QPointF(600, 100), QPointF(650, 150));
    drag(canvas, QPointF(600, 200), QPointF(650, 250));
    QCOMPARE(itemsOfType<QGraphicsPathItem>(canvas).size(), 2);
  }

  void tidyingADiagram() {
    Canvas canvas;
    show(canvas);
    canvas.setShape("Rectangle");
    drag(canvas, QPointF(330, 40), QPointF(430, 100));  // top
    drag(canvas, QPointF(100, 260), QPointF(200, 320)); // children, uneven
    drag(canvas, QPointF(420, 310), QPointF(520, 370));
    canvas.setArrowTool();
    drag(canvas, QPointF(380, 70), QPointF(150, 290));
    drag(canvas, QPointF(380, 70), QPointF(470, 340));
    canvas.setShape("Selection");
    canvas.scene()->clearSelection();
    const auto middles = [&canvas]() {
      QList<QPointF> at;
      for (QGraphicsRectItem *box : itemsOfType<QGraphicsRectItem>(canvas))
        at.append(box->sceneBoundingRect().center());
      return at;
    };
    const QList<QPointF> before = middles();
    canvas.tidyDiagram();
    const QList<QPointF> after = middles();
    QCOMPARE(after[1].y(), after[2].y());
    QVERIFY(after[1].x() < after[2].x()); // left stays left
    QVERIFY(qAbs(after[0].x() - (after[1].x() + after[2].x()) / 2) <= 1);
    // The arrows have come along.
    const QList<QGraphicsItem *> all = canvas.scene()->items();
    for (QGraphicsItemGroup *arrow : itemsOfType<QGraphicsItemGroup>(canvas)) {
      const Attachments::Ends ends = Attachments::endsOf(arrow, all);
      QVERIFY(ends.from && ends.to);
    }
    canvas.undoLastAction();
    QCOMPARE(middles(), before);
    // Without arrows there is nothing to go by.
    Canvas empty;
    show(empty);
    QVERIFY(!empty.tidyDiagram(std::nullopt));
  }

  void searchingElementsKeepsCategoriesFolded() {
    ElementBankPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto *search = panel.findChild<QLineEdit *>("elementSearch");
    QVERIFY(search);
    const auto section = [&panel](const QString &title) -> CategorySection * {
      // Every edit rebuilds the list; drop the sections it replaced.
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      for (auto *found : panel.findChildren<CategorySection *>())
        if (found->title() == title)
          return found;
      return nullptr;
    };
    const auto folded = [&section](const QString &title) {
      return section(title)->isCollapsed();
    };
    QVERIFY(section("People") && section("Backend"));
    section("People")->setCollapsed(true);

    // Results unfold while searching, and Esc brings the folding back.
    QTest::keyClicks(search, "user");
    QVERIFY(section("People"));
    QVERIFY(!folded("People"));
    QTest::keyClick(search, Qt::Key_Escape);
    QVERIFY(search->text().isEmpty());
    QVERIFY(folded("People"));
    QVERIFY(!folded("Backend"));

    // A change made in the full list survives the next search, this time
    // ended with the clear button.
    section("People")->setCollapsed(false);
    section("Backend")->setCollapsed(true);
    QTest::keyClicks(search, "user");
    auto *clear = search->findChild<QToolButton *>();
    QVERIFY(clear);
    clear->click();
    QVERIFY(search->text().isEmpty());
    QVERIFY(!folded("People"));
    QVERIFY(folded("Backend"));
  }
};

QTEST_MAIN(TestWorkflows)
#include "test_workflows.moc"
