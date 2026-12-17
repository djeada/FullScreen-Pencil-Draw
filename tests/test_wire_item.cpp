/**
 * @file test_wire_item.cpp
 * @brief Tests for WireItem and the ElectronicsElementItem pin system.
 */
#include "electronics_elements.h"
#include "wire_item.h"
#include <QCoreApplication>
#include <QGraphicsItemGroup>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QTest>

namespace {

// Two resistors joined by a wire, shown in a view so mouse events reach the
// items the way they do on the canvas.
struct Circuit {
  QGraphicsScene scene{-100, -100, 600, 300};
  QGraphicsView view{&scene};
  ResistorElement *r1 = new ResistorElement();
  ResistorElement *r2 = new ResistorElement();
  WireItem *wire = nullptr;

  Circuit() {
    r1->setPos(0, 0);
    r2->setPos(300, 0);
    scene.addItem(r1);
    scene.addItem(r2);
    wire = new WireItem(r1, 1, r2, 0);
    scene.addItem(wire);
    view.resize(700, 400);
    view.show();
  }

  void send(QEvent::Type type, const QPointF &scenePos, Qt::MouseButton button,
            Qt::MouseButtons buttons) {
    const QPointF pos = view.mapFromScene(scenePos);
    QMouseEvent event(type, pos, view.viewport()->mapToGlobal(pos), button,
                      buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(view.viewport(), &event);
  }
};

} // namespace

class TestWireItem : public QObject {
  Q_OBJECT

private slots:

  // --- Pin tests ----------------------------------------------------------

  void resistorHasTwoPins() {
    ResistorElement r;
    QCOMPARE(r.pins().size(), 2);
    QCOMPARE(r.pins()[0].name, QStringLiteral("pin1"));
    QCOMPARE(r.pins()[1].name, QStringLiteral("pin2"));
  }

  void groundHasOnePin() {
    GroundElement g;
    QCOMPARE(g.pins().size(), 1);
    QCOMPARE(g.pins()[0].name, QStringLiteral("gnd"));
  }

  void transistorHasThreePins() {
    TransistorElement t;
    QCOMPARE(t.pins().size(), 3);
    QCOMPARE(t.pins()[0].name, QStringLiteral("base"));
  }

  void transformerHasFourPins() {
    TransformerElement t;
    QCOMPARE(t.pins().size(), 4);
  }

  void opAmpHasThreePins() {
    OpAmpElement o;
    QCOMPARE(o.pins().size(), 3);
    QCOMPARE(o.pins()[0].name, QStringLiteral("+in"));
    QCOMPARE(o.pins()[1].name, QStringLiteral("-in"));
    QCOMPARE(o.pins()[2].name, QStringLiteral("out"));
  }

  void icChipHasFourPins() {
    ICChipElement ic;
    QCOMPARE(ic.pins().size(), 4);
  }

  void pinScenePosWithoutScene() {
    ResistorElement r;
    r.setPos(100.0, 200.0);
    // Without a scene the item isn't part of a scene graph.
    // mapToScene still works - it maps through pos().
    QPointF p0 = r.pinScenePos(0);
    // pin1 is at item-local (0, ELEM_H/2) == (0, 24)
    QCOMPARE(p0, QPointF(100.0, 224.0));
  }

  void nearestPinFindsClosest() {
    ResistorElement r;
    r.setPos(0, 0);
    // pin1 at (0, 24), pin2 at (64, 24)
    // Point near pin2
    int idx = r.nearestPin(QPointF(62.0, 24.0));
    QCOMPARE(idx, 1);
    // Point near pin1
    idx = r.nearestPin(QPointF(2.0, 24.0));
    QCOMPARE(idx, 0);
    // Point too far from both
    idx = r.nearestPin(QPointF(500.0, 500.0));
    QCOMPARE(idx, -1);
  }

  // --- Wire tests ---------------------------------------------------------

  void wireConnectsTwoElements() {
    QGraphicsScene scene;
    auto *r1 = new ResistorElement();
    auto *r2 = new ResistorElement();
    r1->setPos(0, 0);
    r2->setPos(300, 0);
    scene.addItem(r1);
    scene.addItem(r2);

    auto *wire = new WireItem(r1, 1, r2, 0); // r1 pin2 → r2 pin1
    scene.addItem(wire);

    QCOMPARE(wire->sourceElement(), r1);
    QCOMPARE(wire->sourcePin(), 1);
    QCOMPARE(wire->destElement(), r2);
    QCOMPARE(wire->destPin(), 0);

    // Wire path should be non-empty
    QVERIFY(!wire->path().isEmpty());
  }

  void wireUpdatesWhenElementMoves() {
    QGraphicsScene scene;
    auto *r1 = new ResistorElement();
    auto *r2 = new ResistorElement();
    r1->setPos(0, 0);
    r2->setPos(300, 0);
    scene.addItem(r1);
    scene.addItem(r2);

    auto *wire = new WireItem(r1, 1, r2, 0);
    scene.addItem(wire);

    QPainterPath before = wire->path();

    // Move the second element
    r2->setPos(400, 100);

    QPainterPath after = wire->path();
    // The wire path should have changed
    QVERIFY(before != after);
  }

  void wireDisconnectsOnDestruction() {
    QGraphicsScene scene;
    auto *r1 = new ResistorElement();
    auto *r2 = new ResistorElement();
    r1->setPos(0, 0);
    r2->setPos(300, 0);
    scene.addItem(r1);
    scene.addItem(r2);

    auto *wire = new WireItem(r1, 1, r2, 0);
    scene.addItem(wire);

    // Deleting the wire should not crash when elements still exist
    scene.removeItem(wire);
    delete wire;

    // Moving elements should not crash after wire is deleted
    r1->setPos(50, 50);
    r2->setPos(350, 50);
  }

  void selectingWireDoesNotCrashWhenEndpointIsDeleted() {
    QGraphicsScene scene;
    auto *r1 = new ResistorElement();
    auto *r2 = new ResistorElement();
    r1->setPos(0, 0);
    r2->setPos(300, 0);
    scene.addItem(r1);
    scene.addItem(r2);

    auto *wire = new WireItem(r1, 1, r2, 0);
    scene.addItem(wire);

    wire->setSelected(true);

    scene.removeItem(r2);
    delete r2;

    QCoreApplication::processEvents();

    QVERIFY(wire->isSelected());
    QCOMPARE(scene.items().size(), 2);
  }

  void clickingWireSelectsOnlyTheWire() {
    // Co-selecting the elements made Delete remove the components too.
    Circuit c;
    const QPointF onWire(182, 24);
    c.send(QEvent::MouseButtonPress, onWire, Qt::LeftButton, Qt::LeftButton);
    c.send(QEvent::MouseButtonRelease, onWire, Qt::LeftButton, Qt::NoButton);
    QCoreApplication::processEvents();

    QVERIFY(c.wire->isSelected());
    QVERIFY(!c.r1->isSelected());
    QVERIFY(!c.r2->isSelected());
  }

  void draggingWireMovesBothElements() {
    Circuit c;
    const QPointF onWire(182, 24);
    c.send(QEvent::MouseButtonPress, onWire, Qt::LeftButton, Qt::LeftButton);
    // Selected during the press itself, so the canvas can record them for undo.
    QVERIFY(c.r1->isSelected());
    QVERIFY(c.r2->isSelected());
    c.send(QEvent::MouseMove, onWire + QPointF(10, 40), Qt::NoButton,
           Qt::LeftButton);
    c.send(QEvent::MouseButtonRelease, onWire + QPointF(10, 40), Qt::LeftButton,
           Qt::NoButton);

    QCOMPARE(c.r1->pos(), QPointF(10, 40));
    QCOMPARE(c.r2->pos(), QPointF(310, 40));
    QCOMPARE(c.wire->pos(), QPointF(0, 0));
  }

  void boundingRectCoversHitAreaAndHighlight() {
    Circuit c;
    QVERIFY(c.wire->boundingRect().contains(
        c.wire->path().controlPointRect().adjusted(-3, -3, 3, 3)));
  }

  void wireFollowsRotatedScaledAndGroupedElements() {
    Circuit c;
    auto attached = [&c]() {
      const QPainterPath path = c.wire->path();
      const QPointF start = path.elementAt(0);
      const QPointF end = path.elementAt(path.elementCount() - 1);
      return QLineF(start, c.r1->pinScenePos(1)).length() < 0.01 &&
             QLineF(end, c.r2->pinScenePos(0)).length() < 0.01;
    };

    // What the resize and rotate handles do.
    c.r1->setTransform(QTransform().rotate(90));
    QVERIFY(attached());
    c.r2->setTransform(QTransform::fromScale(2, 2));
    QVERIFY(attached());

    // Grouped elements follow their group, however it is moved or turned.
    QGraphicsItemGroup *group = c.scene.createItemGroup({c.r2});
    group->setPos(40, 70);
    QCoreApplication::processEvents();
    QVERIFY(attached());
    group->setTransform(QTransform().rotate(30));
    QCoreApplication::processEvents();
    QVERIFY(attached());
    c.scene.destroyItemGroup(group);
    QCoreApplication::processEvents();
    QVERIFY(attached());
  }

  void allElementsHavePins() {
    // Every electronics element should have at least one pin
    QVector<ElectronicsElementItem *> elements;
    elements << new ResistorElement() << new CapacitorElement()
             << new InductorElement() << new FuseElement()
             << new CrystalElement() << new TransformerElement()
             << new DiodeElement() << new LEDElement()
             << new TransistorElement() << new MOSFETElement()
             << new OpAmpElement() << new VoltageRegulatorElement()
             << new BatteryElement() << new GroundElement()
             << new SwitchElement() << new RelayElement() << new MotorElement()
             << new PowerSupplyElement() << new MicrocontrollerElement()
             << new ICChipElement() << new SensorElement()
             << new AntennaElement() << new SpeakerElement()
             << new ConnectorElement();

    QGraphicsScene scene;
    for (auto *e : elements) {
      scene.addItem(e);
      QVERIFY2(e->pins().size() >= 1, qPrintable(e->label() + " has no pins"));
    }
  }

  void crossedStubsRouteBetweenPinsWhenThereIsRoom() {
    // Right pin of an upper part to the left pin of a lower part that sits
    // slightly to its left: the stubs cross. With 48 px between the pins
    // the route must pass between them, not loop around the upper part
    // (whose body spans x 640..700 around y 446).
    const QPointF p1(704, 446), p2(687, 494);
    const QPainterPath path =
        WireItem::routeManhattan(p1, PinDir::Right, p2, PinDir::Left);
    const QRectF bounds = path.boundingRect();
    QVERIFY2(bounds.top() >= p1.y() - 0.5,
             "route must not detour above the upper pin");
    bool hasMidChannel = false;
    for (int i = 0; i < path.elementCount(); ++i)
      if (qFuzzyCompare(path.elementAt(i).y, (p1.y() + p2.y()) / 2.0))
        hasMidChannel = true;
    QVERIFY(hasMidChannel);
  }
};

QTEST_MAIN(TestWireItem)
#include "test_wire_item.moc"
