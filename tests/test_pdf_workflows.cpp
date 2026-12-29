/**
 * @file test_pdf_workflows.cpp
 * @brief Annotating PDFs, layers and the window around them, end to end.
 */
#include "../src/core/layer.h"
#include "../src/core/recent_files_manager.h"
#include "../src/core/scene_controller.h"
#include "../src/core/undo_redo_manager.h"
#include "../src/widgets/canvas.h"
#include "../src/widgets/latex_text_item.h"
#include "../src/widgets/layer_panel.h"
#include "../src/widgets/page_thumbnail_panel.h"
#include "../src/widgets/pdf_viewer.h"
#include "../src/widgets/transform_handle_item.h"
#include "../src/windows/main_window.h"
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSplitter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <QTreeWidget>

namespace {

/// A minimal PDF written by hand (QPdfWriter cannot make rotated pages): one
/// line of text near the top left of every page, or no text at all.
QString writePdf(const QTemporaryDir &dir, const QString &name,
                 const QList<QSize> &pages, int rotate = 0,
                 bool withText = true) {
  QList<QByteArray> objects{"<< /Type /Catalog /Pages 2 0 R >>", QByteArray(),
                            "<< /Type /Font /Subtype /Type1 /BaseFont "
                            "/Helvetica >>"};
  QByteArray kids;
  for (const QSize &size : pages) {
    const QByteArray stream = withText
                                  ? "BT /F1 24 Tf 100 " +
                                        QByteArray::number(size.height() - 92) +
                                        " Td (Hello rotated) Tj ET"
                                  : QByteArray("100 100 200 200 re f");
    objects << "<< /Length " + QByteArray::number(stream.size()) +
                   " >>\nstream\n" + stream + "\nendstream";
    const int content = objects.size();
    objects << "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " +
                   QByteArray::number(size.width()) + ' ' +
                   QByteArray::number(size.height()) + "] /Rotate " +
                   QByteArray::number(rotate) +
                   " /Resources << /Font << /F1 3 0 R >> >> /Contents " +
                   QByteArray::number(content) + " 0 R >>";
    kids += QByteArray::number(objects.size()) + " 0 R ";
  }
  objects[1] = "<< /Type /Pages /Kids [" + kids + "] /Count " +
               QByteArray::number(pages.size()) + " >>";

  QByteArray out = "%PDF-1.4\n";
  QList<qsizetype> offsets;
  for (int i = 0; i < objects.size(); ++i) {
    offsets << out.size();
    out += QByteArray::number(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
  }
  const qsizetype xref = out.size();
  out += "xref\n0 " + QByteArray::number(objects.size() + 1) +
         "\n0000000000 65535 f \n";
  for (qsizetype offset : offsets)
    out += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
  out += "trailer\n<< /Size " + QByteArray::number(objects.size() + 1) +
         " /Root 1 0 R >>\nstartxref\n" + QByteArray::number(xref) +
         "\n%%EOF\n";

  QFile file(dir.filePath(name));
  if (!file.open(QIODevice::WriteOnly) || file.write(out) != out.size())
    return QString();
  return file.fileName();
}

const QSize kLetter(612, 792);

void open(PdfViewer &viewer, const QString &path) {
  viewer.resize(900, 700);
  viewer.show();
  QVERIFY(QTest::qWaitForWindowExposed(&viewer));
  QVERIFY(viewer.openPdf(path));
  QApplication::processEvents(); // the fit that follows being shown
}

/// Press at @p from, move in @p steps, release at @p to (scene coordinates).
void drag(PdfViewer &viewer, const QPointF &from, const QPointF &to,
          int steps = 8) {
  QWidget *port = viewer.viewport();
  auto send = [&](QEvent::Type type, const QPoint &pos, Qt::MouseButton button,
                  Qt::MouseButtons buttons) {
    QMouseEvent event(type, pos, port->mapToGlobal(pos), button, buttons,
                      Qt::NoModifier);
    QApplication::sendEvent(port, &event);
  };
  const QPoint a = viewer.mapFromScene(from), b = viewer.mapFromScene(to);
  send(QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
  for (int i = 1; i <= steps; ++i)
    send(QEvent::MouseMove, a + (b - a) * i / steps, Qt::NoButton,
         Qt::LeftButton);
  send(QEvent::MouseButtonRelease, b, Qt::LeftButton, Qt::NoButton);
}

/// The annotations of type T on the page being shown.
template <typename T> QList<T *> annotations(const PdfViewer &viewer) {
  QList<T *> found;
  for (QGraphicsItem *item : viewer.scene()->items())
    if (auto *typed = dynamic_cast<T *>(item);
        typed && item->isVisible() && item != viewer.backgroundImageItem() &&
        viewer.itemStore()->idForItem(item).isValid())
      found.append(typed);
  return found;
}

bool isRed(QRgb p) { return qRed(p) > 180 && qGreen(p) < 90 && qBlue(p) < 90; }

/// Bounding box of the red pixels of @p image.
QRect redArea(const QImage &image) {
  QRect area;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      if (isRed(image.pixel(x, y)))
        area |= QRect(x, y, 1, 1);
  return area;
}

} // namespace

class TestPdfWorkflows : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

  void eraserRemovesWhatItSweepsAcrossAtAnySpeed() {
    QTemporaryDir dir;
    UndoRedoManager history;
    PdfViewer viewer;
    viewer.setUndoRedoManager(&history);
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));

    viewer.setToolType(ToolManager::ToolType::Pen);
    drag(viewer, {300, 300}, {600, 300});
    QCOMPARE(annotations<QGraphicsPathItem>(viewer).size(), 1);

    viewer.setToolType(ToolManager::ToolType::Eraser);
    drag(viewer, {450, 220}, {450, 390}, 1); // one quick flick across it
    QCOMPARE(annotations<QGraphicsPathItem>(viewer).size(), 0);

    viewer.setToolType(ToolManager::ToolType::Rectangle);
    drag(viewer, {200, 400}, {700, 700});
    viewer.setToolType(ToolManager::ToolType::Eraser);
    drag(viewer, {350, 500}, {500, 600}, 1); // inside the outline only
    QCOMPARE(annotations<QGraphicsRectItem>(viewer).size(), 1);
    drag(viewer, {150, 550}, {260, 550}, 1); // across its left side
    QCOMPARE(annotations<QGraphicsRectItem>(viewer).size(), 0);
  }

  void toolSettingsApplyToNewAndSelectedAnnotations() {
    QTemporaryDir dir;
    UndoRedoManager history;
    PdfViewer viewer;
    viewer.setUndoRedoManager(&history);
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));

    viewer.setStrokeStyle(Qt::DashLine);
    viewer.setShapeFillColor(Qt::green);
    viewer.setToolType(ToolManager::ToolType::Rectangle);
    drag(viewer, {200, 300}, {500, 500});
    auto rects = annotations<QGraphicsRectItem>(viewer);
    QCOMPARE(rects.size(), 1);
    QGraphicsRectItem *rect = rects.first();
    QCOMPARE(rect->pen().style(), Qt::CustomDashLine);
    QCOMPARE(rect->brush().color(), QColor(Qt::green));

    viewer.setToolType(ToolManager::ToolType::Selection);
    rect->setSelected(true);
    viewer.setStrokeStyle(Qt::SolidLine);
    viewer.setShapeFillColor(Qt::blue);
    QCOMPARE(rect->pen().style(), Qt::SolidLine);
    QCOMPARE(rect->brush().color(), QColor(Qt::blue));
    viewer.undo();
    QCOMPARE(rect->brush().color(), QColor(Qt::green));
    rect->setSelected(false);

    viewer.setTextSize(40);
    viewer.setToolType(ToolManager::ToolType::Text);
    drag(viewer, {200, 600}, {200, 600}, 1);
    const auto texts = annotations<LatexTextItem>(viewer);
    QCOMPARE(texts.size(), 1);
    QCOMPARE(texts.first()->font().pointSize(), 40);
  }

  void pdfFillStylesRespectTheShapeAndBucketColours() {
    QTemporaryDir dir;
    UndoRedoManager history;
    PdfViewer viewer;
    viewer.setUndoRedoManager(&history);
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));
    viewer.setPenColor(Qt::red);
    viewer.setShapeFillColor(Qt::green);
    viewer.setFillStyle(Qt::RadialGradientPattern);
    viewer.setToolType(ToolManager::ToolType::Rectangle);
    drag(viewer, {200, 300}, {500, 500});
    auto *rect = annotations<QGraphicsRectItem>(viewer).value(0);
    QVERIFY(rect);
    const QBrush gradient = rect->brush();
    QCOMPARE(gradient.style(), Qt::RadialGradientPattern);
    QCOMPARE(gradient.gradient()->stops().first().second, QColor(Qt::green));

    viewer.setToolType(ToolManager::ToolType::Selection);
    rect->setSelected(true);
    viewer.setFillStyle(Qt::DiagCrossPattern);
    QCOMPARE(rect->brush(), QBrush(Qt::green, Qt::DiagCrossPattern));
    viewer.undo();
    QCOMPARE(rect->brush(), gradient);
    viewer.setFillStyle(Qt::ConicalGradientPattern);
    viewer.setShapeFillColor(Qt::blue);
    QCOMPARE(rect->brush().style(), Qt::ConicalGradientPattern);
    QCOMPARE(rect->brush().gradient()->stops().first().second, QColor(Qt::blue));
    viewer.setToolType(ToolManager::ToolType::Fill);
    const QBrush bucket = viewer.currentBrush();
    QCOMPARE(bucket.style(), Qt::ConicalGradientPattern);
    QCOMPARE(bucket.gradient()->stops().first().second, QColor(Qt::red));
  }

  void highlighterIsAsTallAsALineAndShowsAShortDrag() {
    QTemporaryDir dir;
    PdfViewer viewer;
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));
    viewer.setToolType(ToolManager::ToolType::Highlighter);
    drag(viewer, {300, 300}, {330, 300}, 1);
    const auto strokes = annotations<QGraphicsPathItem>(viewer);
    QCOMPARE(strokes.size(), 1);
    QVERIFY(strokes.first()->pen().widthF() >= 30.0);
    QVERIFY(strokes.first()->path().boundingRect().width() > 25.0);
  }

  void annotationsCannotLeaveThePage() {
    QTemporaryDir dir;
    UndoRedoManager history;
    PdfViewer viewer;
    viewer.setUndoRedoManager(&history);
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));
    const QRectF page = viewer.scene()->sceneRect();

    viewer.setToolType(ToolManager::ToolType::Rectangle);
    drag(viewer, {300, 300}, {500, 450});
    QGraphicsRectItem *rect = annotations<QGraphicsRectItem>(viewer).value(0);
    QVERIFY(rect);

    viewer.setToolType(ToolManager::ToolType::Selection);
    drag(viewer, {300, 375}, {-600, 375}); // by its left side, far out
    QVERIFY(rect->sceneBoundingRect().left() >= page.left() - 0.5);
    QVERIFY(rect->sceneBoundingRect().left() < page.left() + 5);
    viewer.undo();
    QVERIFY(rect->sceneBoundingRect().left() > 250);

    viewer.setToolType(ToolManager::ToolType::Pen);
    drag(viewer, {100, 800}, {-300, 800});
    const auto strokes = annotations<QGraphicsPathItem>(viewer);
    QCOMPARE(strokes.size(), 1);
    const qreal left = strokes.first()->path().boundingRect().left();
    // The smoothing may swing a few pixels past the last points.
    QVERIFY2(left >= page.left() - 8, qPrintable(QString::number(left)));
  }

  void aSelectedShapeCanBeResizedByItsHandle() {
    QTemporaryDir dir;
    UndoRedoManager history;
    PdfViewer viewer;
    viewer.setUndoRedoManager(&history);
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));

    viewer.setToolType(ToolManager::ToolType::Rectangle);
    drag(viewer, {300, 300}, {500, 450});
    QGraphicsRectItem *rect = annotations<QGraphicsRectItem>(viewer).value(0);
    QVERIFY(rect);
    const QRectF before = rect->sceneBoundingRect();

    viewer.setToolType(ToolManager::ToolType::Selection);
    rect->setSelected(true);
    auto handleCount = [&viewer]() {
      int count = 0;
      for (QGraphicsItem *item : viewer.scene()->items())
        count += dynamic_cast<TransformHandleItem *>(item) != nullptr;
      return count;
    };
    QCOMPARE(handleCount(), 1);

    drag(viewer, before.bottomRight(), before.bottomRight() + QPointF(120, 90));
    const QRectF after = rect->sceneBoundingRect();
    QVERIFY2(after.width() > before.width() + 80, "width did not grow");
    QVERIFY2(after.height() > before.height() + 60, "height did not grow");
    viewer.undo();
    QVERIFY(qAbs(rect->sceneBoundingRect().width() - before.width()) < 1.0);
    viewer.redo();
    QVERIFY(qAbs(rect->sceneBoundingRect().width() - after.width()) < 1.0);

    rect->setSelected(true);
    QCOMPARE(handleCount(), 1);
    viewer.deleteSelectedItems();
    QCOMPARE(handleCount(), 0);
    viewer.undo();
    rect = annotations<QGraphicsRectItem>(viewer).value(0);
    QVERIFY(rect);

    rect->setSelected(true);
    viewer.setToolType(ToolManager::ToolType::Pen);
    QCOMPARE(handleCount(), 0);

    // Closing with a selection takes the handles down safely.
    viewer.setToolType(ToolManager::ToolType::Selection);
    rect->setSelected(true);
    viewer.closePdf();
    QCOMPARE(handleCount(), 0);
  }

  void severalShapesResizeTogetherWithoutDrifting() {
    QTemporaryDir dir;
    UndoRedoManager history;
    PdfViewer viewer;
    viewer.setUndoRedoManager(&history);
    open(viewer, writePdf(dir, "a.pdf", {kLetter}));
    viewer.setToolType(ToolManager::ToolType::Rectangle);
    drag(viewer, {100, 200}, {200, 260});
    drag(viewer, {250, 300}, {350, 360});
    viewer.setToolType(ToolManager::ToolType::Selection);
    const auto rects = annotations<QGraphicsRectItem>(viewer);
    QCOMPARE(rects.size(), 2);
    for (QGraphicsRectItem *rect : rects)
      rect->setSelected(true);
    const auto box = [&rects]() {
      return rects[0]->sceneBoundingRect() | rects[1]->sceneBoundingRect();
    };
    const QRectF before = box();

    // Out and back within one drag leaves them as they were.
    QWidget *port = viewer.viewport();
    auto send = [&](QEvent::Type type, const QPointF &at,
                    Qt::MouseButtons buttons) {
      const QPoint pos = viewer.mapFromScene(at);
      QMouseEvent event(type, pos, port->mapToGlobal(pos),
                        type == QEvent::MouseMove ? Qt::NoButton
                                                  : Qt::LeftButton,
                        buttons, Qt::NoModifier);
      QApplication::sendEvent(port, &event);
    };
    send(QEvent::MouseButtonPress, before.bottomRight(), Qt::LeftButton);
    send(QEvent::MouseMove, before.bottomRight() + QPointF(150, 90),
         Qt::LeftButton);
    QVERIFY(box().width() > before.width() + 80);
    send(QEvent::MouseMove, before.bottomRight(), Qt::LeftButton);
    send(QEvent::MouseButtonRelease, before.bottomRight(), Qt::NoButton);
    QVERIFY(qAbs(box().width() - before.width()) < 2.0);
    QVERIFY(qAbs(box().height() - before.height()) < 2.0);

    drag(viewer, box().bottomRight(), box().bottomRight() + QPointF(150, 90));
    const QRectF after = box();
    QVERIFY(after.width() > before.width() + 80);
    viewer.undo();
    QVERIFY(qAbs(box().width() - before.width()) < 1.0);
    viewer.redo();
    QVERIFY(qAbs(box().width() - after.width()) < 1.0);
  }

  void pagesFillTheWidthAndStartAtTheirLeftEdge() {
    QTemporaryDir dir;
    PdfViewer viewer;
    open(viewer, writePdf(dir, "a.pdf", {kLetter, QSize(1224, 792)}));
    auto pageWidth = [&viewer]() {
      return viewer.transform().mapRect(viewer.scene()->sceneRect()).width();
    };
    QVERIFY(qAbs(pageWidth() - viewer.viewport()->width()) < 45);
    viewer.nextPage();
    QApplication::processEvents();
    QVERIFY(qAbs(pageWidth() - viewer.viewport()->width()) < 45);

    viewer.previousPage();
    viewer.setZoomPercent(200);
    QApplication::processEvents();
    viewer.horizontalScrollBar()->setValue(
        viewer.horizontalScrollBar()->maximum());
    viewer.nextPage();
    QApplication::processEvents();
    QCOMPARE(viewer.horizontalScrollBar()->value(),
             viewer.horizontalScrollBar()->minimum());
    QCOMPARE(qRound(viewer.zoomLevel()), 200); // a chosen zoom is kept
  }

  void searchHighlightsCoverTheTextOfRotatedPages_data() {
    QTest::addColumn<int>("rotate");
    for (int angle : {0, 90, 180, 270})
      QTest::addRow("%d", angle) << angle;
  }

  void searchHighlightsCoverTheTextOfRotatedPages() {
    QFETCH(int, rotate);
    QTemporaryDir dir;
    PdfViewer viewer;
    open(viewer, writePdf(dir, "a.pdf", {kLetter}, rotate));
    viewer.openSearch();
    QLineEdit *field = viewer.findChild<QLineEdit *>();
    QVERIFY(field);
    field->setText("Hello rotated");
    QTRY_VERIFY(!viewer.searchHighlights().isEmpty());

    const QImage page = viewer.renderAnnotatedPage(0, viewer.renderDpi());
    int ink = 0, highlighted = 0;
    for (int y = 0; y < page.height(); ++y) {
      for (int x = 0; x < page.width(); ++x) {
        if (qGray(page.pixel(x, y)) > 128)
          continue;
        ++ink;
        for (const QRectF &rect : viewer.searchHighlights()) {
          if (rect.adjusted(-2, -2, 2, 2).contains(x, y)) {
            ++highlighted;
            break;
          }
        }
      }
    }
    QVERIFY(ink > 200);
    QVERIFY2(highlighted > ink * 9 / 10,
             qPrintable(QString("%1 of %2").arg(highlighted).arg(ink)));
  }

  void exportKeepsEveryPagesAnnotationsAndTheViewRotation() {
    QTemporaryDir dir;
    PdfViewer viewer;
    open(viewer, writePdf(dir, "a.pdf", {kLetter, kLetter}));
    viewer.setPenColor(Qt::red);
    viewer.setPenWidth(12);
    viewer.goToPage(1);
    viewer.setToolType(ToolManager::ToolType::Pen);
    drag(viewer, {100, 100}, {400, 100});
    viewer.goToPage(0);
    viewer.rotatePageRight();

    const QString out = dir.filePath("out.pdf");
    QVERIFY(viewer.exportAnnotatedPdf(out));
    QPdfDocument exported;
    QCOMPARE(exported.load(out), QPdfDocument::Error::None);
    QCOMPARE(exported.pageCount(), 2);
    for (int i = 0; i < 2; ++i) {
      const QSizeF size = exported.pagePointSize(i);
      QVERIFY2(size.width() > size.height(), "page was not turned");
    }
    // A stroke near the top left is near the top right after a right turn,
    // running downwards.
    const QImage page = exported.render(1, QSize(792, 612));
    const QRect ink = redArea(page);
    QVERIFY(!ink.isNull());
    QVERIFY(ink.center().x() > page.width() * 3 / 4);
    QVERIFY(ink.center().y() < page.height() / 2);
    QVERIFY(ink.height() > ink.width() * 3);
    QVERIFY(redArea(exported.render(0, QSize(792, 612))).isNull());
    // The page on screen is as it was.
    QCOMPARE(viewer.currentPage(), 0);
    QCOMPARE(annotations<QGraphicsPathItem>(viewer).size(), 0);
  }

  void selectableTextIsDetected() {
    QTemporaryDir dir;
    PdfViewer viewer;
    open(viewer, writePdf(dir, "text.pdf", {kLetter}));
    QVERIFY(viewer.hasSelectableText());
    QVERIFY(viewer.openPdf(writePdf(dir, "none.pdf", {kLetter}, 0, false)));
    QVERIFY(!viewer.hasSelectableText());
  }

  void thumbnailsShowAnnotations() {
    QTemporaryDir dir;
    MainWindow window;
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openPath(writePdf(dir, "a.pdf", {kLetter, kLetter}));
    auto *viewer = window.findChild<PdfViewer *>();
    auto *panel = window.findChild<PageThumbnailPanel *>();
    QVERIFY(viewer && viewer->hasPdf() && panel);
    auto *list = panel->findChild<QListWidget *>();
    QVERIFY(list);
    QTRY_COMPARE(list->count(), 2);
    auto redOnFirst = [list]() {
      const QIcon icon = list->item(0)->icon();
      return !redArea(icon.pixmap(list->iconSize()).toImage()).isNull();
    };
    QVERIFY(!redOnFirst());

    viewer->setPenColor(Qt::red);
    viewer->setPenWidth(30);
    viewer->setToolType(ToolManager::ToolType::Pen);
    drag(*viewer, {200, 300}, {900, 300});
    QTRY_VERIFY(redOnFirst());
    viewer->undo();
    QTRY_VERIFY(!redOnFirst());
  }

  void typedPdfZoomKeepsTheFieldInSyncWithTheViewer() {
    QTemporaryDir dir;
    MainWindow window;
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openPath(writePdf(dir, "zoom.pdf", {QSize(200, 300)}));
    QApplication::processEvents();

    auto *viewer = window.findChild<PdfViewer *>();
    auto *toolbar = window.findChild<QToolBar *>("pdfToolBar");
    QVERIFY(viewer && viewer->hasPdf() && toolbar);
    auto *combo = toolbar->findChild<QComboBox *>();
    QVERIFY(combo && combo->lineEdit());
    const int presets = combo->count();
    combo->setFocus();
    auto enter = [combo](const QString &text) {
      combo->clearEditText();
      QTest::keyClicks(combo, text);
      QTest::keyClick(combo, Qt::Key_Return);
    };

    // Restore the displayed percentage without rounding the actual zoom.
    viewer->setZoomPercent(137.4);
    QSignalSpy changes(viewer, &PdfViewer::zoomChanged);
    for (const auto *text : {"1%25", "abc", "9", "501", "125%%", "12.5", "5",
                             ""}) {
      enter(text);
      QCOMPARE(combo->currentText(), QString("137%"));
      QCOMPARE(viewer->zoomLevel(), 137.4);
    }
    QVERIFY(changes.isEmpty());

    enter("125");
    QCOMPARE(combo->currentText(), QString("125%"));
    QCOMPARE(qRound(viewer->zoomLevel()), 125);
    enter("10");
    QCOMPARE(combo->currentText(), QString("10%"));
    QCOMPARE(qRound(viewer->zoomLevel()), 10);
    viewer->zoomIn();
    QVERIFY(viewer->zoomLevel() > 10);
    enter("125%");
    QCOMPARE(qRound(viewer->zoomLevel()), 125);
    enter("500");
    QCOMPARE(qRound(viewer->zoomLevel()), 500);
    QCOMPARE(combo->count(), presets);

    const int index = combo->findText("75%");
    QVERIFY(index >= 0);
    combo->setCurrentIndex(index);
    emit combo->activated(index);
    QCOMPARE(qRound(viewer->zoomLevel()), 75);
  }

  void aPdfGetsTheWholeWidthAndIsRemembered() {
    QTemporaryDir dir;
    MainWindow window;
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QString path = writePdf(dir, "recent.pdf", {kLetter});
    window.openPath(path);
    QApplication::processEvents();

    auto *splitter = window.findChild<QSplitter *>("workspaceSplitter");
    auto *canvas = window.findChild<Canvas *>();
    auto *viewer = window.findChild<PdfViewer *>();
    QVERIFY(splitter && canvas && viewer && viewer->hasPdf());
    QVERIFY(splitter->sizes().contains(0)); // nothing to see on the canvas
    QVERIFY(RecentFilesManager::instance().recentFiles().contains(
        QFileInfo(path).canonicalFilePath()));

    // Closing it brings back the canvas' own zoom in the status bar.
    auto *zoom = window.findChild<QLabel *>("zoomStatus");
    QVERIFY(zoom);
    viewer->setZoomPercent(175);
    QVERIFY(zoom->text().contains("175"));
    QVERIFY(QMetaObject::invokeMethod(&window, "onClosePdf"));
    QVERIFY(zoom->text().contains(
        QString::number(qRound(canvas->getCurrentZoom()))));
    QVERIFY(!zoom->text().contains("175"));
  }

  void toolKeysWorkWhileTheLayerListHasTheKeyboard() {
    MainWindow window;
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *panel = window.findChild<LayerPanel *>();
    auto *tool = window.findChild<QLabel *>("toolStatus");
    QVERIFY(panel && tool);
    auto *tree = panel->findChild<QTreeWidget *>();
    QVERIFY(tree);
    tree->setFocus();
    QTest::keyClick(tree, Qt::Key_R);
    QVERIFY2(tool->text().contains("Rect"), qPrintable(tool->text()));
    QTest::keyClick(tree, Qt::Key_P);
    QVERIFY2(tool->text().contains("Pen"), qPrintable(tool->text()));
  }

  void hidingALayerCanBeUndone() {
    MainWindow window;
    auto *panel = window.findChild<LayerPanel *>();
    auto *canvas = window.findChild<Canvas *>();
    QVERIFY(panel && canvas && canvas->layerManager());
    LayerManager *layers = canvas->layerManager();
    for (const char *slot : {"onVisibilityToggled", "onLockToggled"}) {
      QVERIFY(QMetaObject::invokeMethod(panel, slot));
      QVERIFY(!layers->activeLayer()->isVisible() ||
              layers->activeLayer()->isLocked());
      QTest::keyClick(&window, Qt::Key_Z, Qt::ControlModifier);
      QVERIFY(layers->activeLayer()->isVisible());
      QVERIFY(!layers->activeLayer()->isLocked());
    }
  }

  void mergingLayersKeepsTheirLook() {
    QGraphicsScene scene(0, 0, 100, 100);
    SceneController controller(&scene);
    LayerManager manager(&scene);
    controller.setLayerManager(&manager);
    manager.setItemStore(controller.itemStore());

    auto *below = new QGraphicsRectItem(0, 0, 100, 100);
    below->setPen(Qt::NoPen);
    below->setBrush(Qt::white);
    controller.addItem(below);
    manager.createLayer("Upper");
    manager.setActiveLayer(manager.layerCount() - 1);
    auto *above = new QGraphicsRectItem(20, 20, 60, 60);
    above->setPen(Qt::NoPen);
    above->setBrush(Qt::red);
    controller.addItem(above);
    manager.activeLayer()->setOpacity(0.5);

    auto pixels = [&scene]() {
      QImage image(100, 100, QImage::Format_RGB32);
      image.fill(Qt::black);
      QPainter painter(&image);
      scene.render(&painter, image.rect(), image.rect());
      return image;
    };
    const QImage before = pixels();
    QVERIFY(manager.mergeDownNeedsPicture(manager.layerCount() - 1));
    QVERIFY(manager.mergeDown(manager.layerCount() - 1));
    const QImage after = pixels();
    for (const QPoint &p : {QPoint(5, 5), QPoint(50, 50)}) {
      const QColor a = before.pixelColor(p), b = after.pixelColor(p);
      QVERIFY(qAbs(a.red() - b.red()) < 4);
      QVERIFY(qAbs(a.green() - b.green()) < 4);
      QVERIFY(qAbs(a.blue() - b.blue()) < 4);
    }
  }
};

int main(int argc, char **argv) {
  // Settings (recent files, window layout) must not be the user's own. Test
  // mode alone does not redirect QSettings.
  QTemporaryDir config;
  qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
  QApplication app(argc, argv);
  TestPdfWorkflows test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_pdf_workflows.moc"
