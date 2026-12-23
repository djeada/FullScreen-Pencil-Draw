/**
 * @file test_diagram_layout.cpp
 * @brief Where the layout engine puts the boxes of a diagram.
 */
#include "../src/core/diagram_layout.h"
#include <QElapsedTimer>
#include <QLineF>
#include <QRectF>
#include <QTest>

using namespace DiagramLayout;

namespace {
QList<Node> boxes(int count, const QSizeF &size = QSizeF(120, 60)) {
  return QList<Node>(count, Node{size, QPointF()});
}

QRectF frame(const QPointF &centre, const QSizeF &size) {
  return QRectF(centre - QPointF(size.width(), size.height()) / 2, size);
}

/// Boxes that touch each other.
int overlaps(const QList<Node> &nodes, const QList<QPointF> &at) {
  int count = 0;
  for (int i = 0; i < at.size(); ++i)
    for (int j = i + 1; j < at.size(); ++j)
      count += frame(at[i], nodes[i].size)
                   .adjusted(-5, -5, 5, 5)
                   .intersects(frame(at[j], nodes[j].size));
  return count;
}

/// Arrows, drawn straight, that run over a box they do not belong to.
int runsOver(const QList<Node> &nodes, const QList<Edge> &edges,
             const QList<QPointF> &at) {
  int count = 0;
  for (const Edge &edge : edges) {
    const QLineF line(at[edge.from], at[edge.to]);
    for (int i = 0; i < at.size(); ++i) {
      if (i == edge.from || i == edge.to)
        continue;
      const QRectF r = frame(at[i], nodes[i].size);
      const QLineF sides[] = {{r.topLeft(), r.topRight()},
                              {r.topRight(), r.bottomRight()},
                              {r.bottomRight(), r.bottomLeft()},
                              {r.bottomLeft(), r.topLeft()}};
      for (const QLineF &side : sides)
        if (line.intersects(side, nullptr) == QLineF::BoundedIntersection) {
          ++count;
          break;
        }
    }
  }
  return count;
}
} // namespace

class TestDiagramLayout : public QObject {
  Q_OBJECT

private slots:
  void nothingAndOne() {
    QVERIFY(place({}, {}).isEmpty());
    const QList<QPointF> one = place(boxes(1), {});
    QCOMPARE(one.size(), 1);
    QCOMPARE(one.first(), QPointF(60, 30)); // starts at the origin
  }

  void chainRunsStraightInEveryDirection() {
    const QList<Edge> chain = {{0, 1, {}}, {1, 2, {}}};
    Options options;
    QList<QPointF> at = place(boxes(3), chain, options);
    QCOMPARE(at[0].x(), at[2].x());
    QVERIFY(at[0].y() < at[1].y() && at[1].y() < at[2].y());
    options.direction = Direction::Up;
    at = place(boxes(3), chain, options);
    QVERIFY(at[0].y() > at[1].y() && at[1].y() > at[2].y());
    options.direction = Direction::Right;
    at = place(boxes(3), chain, options);
    QCOMPARE(at[0].y(), at[2].y());
    QVERIFY(at[0].x() < at[1].x() && at[1].x() < at[2].x());
    options.direction = Direction::Left;
    at = place(boxes(3), chain, options);
    QVERIFY(at[0].x() > at[1].x() && at[1].x() > at[2].x());
  }

  void parentIsCentredOverItsChildren() {
    const QList<QPointF> at = place(boxes(3), {{0, 1, {}}, {0, 2, {}}});
    QCOMPARE(at[1].y(), at[2].y());
    QVERIFY(qAbs(at[0].x() - (at[1].x() + at[2].x()) / 2) < 0.5);
  }

  void circlesEnd() {
    const QList<Edge> circle = {{0, 1, {}}, {1, 2, {}}, {2, 0, {}}};
    const QList<QPointF> at = place(boxes(3), circle);
    QVERIFY(at[0].y() < at[1].y() && at[1].y() < at[2].y());
    QCOMPARE(overlaps(boxes(3), at), 0);
    // An arrow to itself, or to nowhere, is no reason to fail.
    QCOMPARE(place(boxes(2), {{0, 0, {}}, {0, 7, {}}, {-1, 1, {}}}).size(), 2);
  }

  void longArrowsPassBesideBoxes() {
    // 0 -> 1 -> 2 -> 3 and a shortcut from 0 to 3
    const QList<Edge> edges = {{0, 1, {}}, {1, 2, {}}, {2, 3, {}}, {0, 3, {}}};
    const QList<QPointF> at = place(boxes(4), edges);
    QCOMPARE(overlaps(boxes(4), at), 0);
    QCOMPARE(runsOver(boxes(4), edges, at), 0);
  }

  void untanglesCrossings() {
    // Given in an order that would cross
    const QList<Edge> edges = {{0, 3, {}}, {1, 2, {}}};
    const QList<QPointF> joined =
        place(boxes(5), edges + QList<Edge>{{4, 0, {}}, {4, 1, {}}});
    QCOMPARE((joined[0].x() < joined[1].x()), (joined[3].x() < joined[2].x()));
  }

  void labelsGetRoom() {
    const QList<QPointF> plain = place(boxes(2), {{0, 1, {}}});
    const QList<QPointF> labelled = place(boxes(2), {{0, 1, QSizeF(60, 90)}});
    QVERIFY(labelled[1].y() - labelled[0].y() >
            plain[1].y() - plain[0].y() + 20);
  }

  void separatePartsStandSideBySide() {
    const QList<QPointF> at = place(boxes(4), {{0, 1, {}}, {2, 3, {}}});
    QCOMPARE(overlaps(boxes(4), at), 0);
    QCOMPARE(at[0].y(), at[2].y());
    QVERIFY(at[2].x() > at[0].x() + 120);
  }

  void hintsKeepTheOrder() {
    QList<Node> nodes = boxes(4);
    nodes[1].hint = {300, 100};
    nodes[2].hint = {200, 100};
    nodes[3].hint = {100, 100};
    Options options;
    options.useHints = true;
    const QList<QPointF> at =
        place(nodes, {{0, 1, {}}, {0, 2, {}}, {0, 3, {}}}, options);
    QVERIFY(at[3].x() < at[2].x() && at[2].x() < at[1].x());
  }

  void realisticGraphsAreClean() {
    // A web shop: 11 parts of different sizes
    QList<Node> nodes = boxes(11);
    nodes[4].size = {240, 80};
    nodes[7].size = {80, 120};
    const QList<Edge> edges = {{0, 1, {}}, {0, 2, {}}, {1, 3, {}}, {2, 3, {}},
                               {3, 4, {}}, {3, 5, {}}, {3, 6, {}}, {4, 7, {}},
                               {5, 7, {}}, {5, 8, {}}, {6, 9, {}}, {8, 10, {}},
                               {9, 10, {}}};
    const QList<QPointF> at = place(nodes, edges);
    QCOMPARE(overlaps(nodes, at), 0);
    QCOMPARE(runsOver(nodes, edges, at), 0);
    QCOMPARE(place(nodes, edges), at); // always the same
  }

  void largeGraphsStayQuick() {
    QList<Edge> edges;
    for (int i = 1; i < 200; ++i)
      edges.append({(i - 1) / 3, i, {}});
    for (int i = 0; i < 60; ++i)
      edges.append({i, 199 - i, {}});
    QElapsedTimer timer;
    timer.start();
    const QList<QPointF> at = place(boxes(200), edges);
    qInfo("200 boxes, %d arrows: %lld ms", int(edges.size()), timer.elapsed());
    QCOMPARE(overlaps(boxes(200), at), 0);
    // Well under a second when optimised; this only catches runaway growth.
    QVERIFY(timer.elapsed() < 30000);
  }
};

QTEST_GUILESS_MAIN(TestDiagramLayout)
#include "test_diagram_layout.moc"
