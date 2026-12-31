/**
 * @file drawing_tools.cpp
 */
#include "drawing_tools.h"
#include "../core/action.h"
#include "../core/animation_exporter.h"
#include "../core/app_constants.h"
#include "../core/box_item.h"
#include "../core/diagram_layout.h"
#include "../core/document_exporter.h"
#include "../core/item_store.h"
#include "../core/project_serializer.h"
#include "../core/sketch_look.h"
#include "../core/undo_redo_manager.h"
#include "../tools/tool.h"
#include "../widgets/architecture_elements.h"
#include "../widgets/attachments.h"
#include "../widgets/brush_stroke_item.h"
#include "../widgets/canvas.h"
#include "../widgets/electronics_elements.h"
#include "../widgets/element_factory.h"
#include "../widgets/latex_text_item.h"
#include "../widgets/mermaid_text_item.h"
#include "../widgets/raster_layer_item.h"
#include "../widgets/text_on_path_item.h"
#include "../widgets/wire_item.h"
#include "layout_check.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QImageReader>
#include <QJsonDocument>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <cmath>
#include <optional>

namespace {

constexpr int kTextSize = 14;
constexpr qreal kLineWidth = 2;
const QString kFont = QStringLiteral("Arial");

/// The installed font family called @p name, whatever its case; empty if
/// there is none.
QString installedFont(const QString &name) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  const QStringList families = QFontDatabase::families();
#else
  const QStringList families = QFontDatabase().families();
#endif
  for (const QString &family : families)
    if (family.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
      return family;
  return {};
}

bool isHatched(const QBrush &brush) {
  return brush.style() > Qt::SolidPattern &&
         brush.style() <= Qt::DiagCrossPattern;
}

double rounded(double value) { return std::round(value * 10) / 10; }

/// Change words that are on the canvas already. The canvas records a change
/// of its own when they differ from what it last knew, so it is told first.
void rewrite(LatexTextItem *text, const QString &words) {
  text->setProperty("editUndoText", words);
  text->setText(words);
}

QJsonObject toJson(const QRectF &rect) {
  return {{"x", rounded(rect.x())},
          {"y", rounded(rect.y())},
          {"width", rounded(rect.width())},
          {"height", rounded(rect.height())}};
}

QRectF toRect(const QJsonObject &from) {
  return QRectF(from["x"].toDouble(), from["y"].toDouble(),
                from["width"].toDouble(), from["height"].toDouble());
}

QString toText(const QColor &color) {
  return color.name(color.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb);
}

QPolygonF toPoints(const QJsonValue &from) {
  QPolygonF points;
  for (const QJsonValue &one : from.toArray())
    points << QPointF(one.toArray().at(0).toDouble(),
                      one.toArray().at(1).toDouble());
  return points;
}

QPolygonF diamond(const QRectF &r) {
  return QPolygonF(
      {QPointF(r.center().x(), r.top()), QPointF(r.right(), r.center().y()),
       QPointF(r.center().x(), r.bottom()), QPointF(r.left(), r.center().y())});
}

bool isDiamond(const QPolygonF &p) {
  if (p.size() != 4)
    return false;
  const QRectF r = p.boundingRect();
  return p == diamond(r);
}

/// Smooth line through all of @p points.
QPainterPath curveThrough(const QPolygonF &points) {
  QPainterPath path(points.first());
  for (int i = 0; i + 1 < points.size(); ++i) {
    const QPointF before = points.at(qMax(0, i - 1)), a = points.at(i),
                  b = points.at(i + 1),
                  after = points.at(qMin(int(points.size()) - 1, i + 2));
    path.cubicTo(a + (b - before) / 6, b - (after - a) / 6, b);
  }
  return path;
}

QString symbolName(const QGraphicsItem *item) {
  if (const auto *arch = dynamic_cast<const ArchitectureElementItem *>(item))
    return arch->label();
  if (const auto *part = dynamic_cast<const ElectronicsElementItem *>(item))
    return part->label();
  return {};
}

QString kindOf(QGraphicsItem *item) {
  if (const Attachments::Connector line = Attachments::asConnector(item))
    return line.head ? QStringLiteral("arrow") : QStringLiteral("line");
  if (!diagramElementId(item).isEmpty())
    return QStringLiteral("symbol");
  if (dynamic_cast<QGraphicsRectItem *>(item))
    return QStringLiteral("rectangle");
  if (dynamic_cast<QGraphicsEllipseItem *>(item))
    return QStringLiteral("ellipse");
  if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(item))
    return isDiamond(polygon->polygon()) ? QStringLiteral("diamond")
                                         : QStringLiteral("polygon");
  if (dynamic_cast<LatexTextItem *>(item))
    return QStringLiteral("text");
  if (dynamic_cast<TextOnPathItem *>(item))
    return QStringLiteral("text_on_path");
  if (dynamic_cast<MermaidTextItem *>(item))
    return QStringLiteral("mermaid");
  if (item->type() == WireItem::Type)
    return QStringLiteral("wire");
  if (dynamic_cast<QGraphicsPixmapItem *>(item))
    return QStringLiteral("image");
  if (dynamic_cast<RasterLayerItem *>(item))
    return QStringLiteral("paint");
  if (item->data(AppConstants::CurveDataKey).toBool())
    return QStringLiteral("curve");
  if (dynamic_cast<QGraphicsPathItem *>(item) ||
      dynamic_cast<BrushStrokeItem *>(item))
    return QStringLiteral("freehand");
  if (dynamic_cast<QGraphicsItemGroup *>(item))
    return QStringLiteral("group");
  return QStringLiteral("object");
}

/// Where an object is, by its geometry rather than its ink.
QRectF frameOf(QGraphicsItem *item) {
  if (const Attachments::Connector line = Attachments::asConnector(item)) {
    const QLineF l = Attachments::sceneLine(line);
    return QRectF(l.p1(), l.p2()).normalized();
  }
  return Attachments::isShape(item) ? Attachments::outline(item).boundingRect()
                                    : Attachments::wordsRect(item);
}

/// Where the way from @p inside to @p towards leaves @p outline.
QPointF wayOut(const QPainterPath &outline, QPointF inside, QPointF towards) {
  if (!outline.contains(inside))
    return inside;
  if (outline.contains(towards))
    return towards;
  for (int i = 0; i < 40; ++i) {
    const QPointF middle = (inside + towards) / 2;
    (outline.contains(middle) ? inside : towards) = middle;
  }
  return inside;
}

/// Tells that a shape was made larger than asked.
QString grownNote(const QString &type, const QString &words,
                  const QRectF &asked, const QRectF &made) {
  QString said = words.simplified();
  if (said.size() > 30)
    said = said.left(29) + QChar(0x2026);
  return QStringLiteral("The %1 \"%2\" was made %3 x %4 instead of %5 x %6 "
                        "so that its label fits.")
      .arg(type, said)
      .arg(made.width())
      .arg(made.height())
      .arg(asked.width())
      .arg(asked.height());
}

/// From edge to edge; @p aside keeps parallel arrows apart.
QLineF between(const QGraphicsItem *from, const QGraphicsItem *to,
               qreal aside = 0) {
  const QPainterPath a = Attachments::outline(from),
                     b = Attachments::outline(to);
  const QPointF start = a.boundingRect().center(),
                end = b.boundingRect().center();
  const QLineF middle(start, end);
  if (middle.length() < 1)
    return middle;
  if (qFuzzyIsNull(aside))
    return QLineF(Attachments::borderPoint(a, end),
                  Attachments::borderPoint(b, start));
  const QLineF normal = middle.normalVector().unitVector();
  const QPointF shift = QPointF(normal.dx(), normal.dy()) * aside;
  return QLineF(wayOut(a, start + shift, end + shift),
                wayOut(b, end + shift, start + shift));
}

DiagramLayout::Direction directionFrom(const QString &name) {
  if (name == QLatin1String("right"))
    return DiagramLayout::Direction::Right;
  if (name == QLatin1String("up"))
    return DiagramLayout::Direction::Up;
  if (name == QLatin1String("left"))
    return DiagramLayout::Direction::Left;
  return DiagramLayout::Direction::Down;
}

QJsonObject catalogueFile() {
  static const QJsonObject file = [] {
    QFile source(QStringLiteral(":/mcp/tools.json"));
    if (!source.open(QIODevice::ReadOnly))
      return QJsonObject();
    return QJsonDocument::fromJson(source.readAll()).object();
  }();
  return file;
}

/// Put in the shared properties an object asks for with "@use".
QJsonValue expanded(const QJsonValue &value, const QJsonObject &shared) {
  if (value.isArray()) {
    QJsonArray result;
    for (const QJsonValue &one : value.toArray())
      result.append(expanded(one, shared));
    return result;
  }
  if (!value.isObject())
    return value;
  QJsonObject result;
  const QJsonObject object = value.toObject();
  for (auto it = object.begin(); it != object.end(); ++it) {
    if (it.key() != QLatin1String("@use")) {
      result[it.key()] = expanded(it.value(), shared);
      continue;
    }
    for (const QJsonValue &name : it.value().toArray()) {
      const QJsonObject part =
          expanded(shared[name.toString()], shared).toObject();
      for (auto p = part.begin(); p != part.end(); ++p)
        result[p.key()] = p.value();
    }
  }
  return result;
}

} // namespace

/// How something should look; what is not set stays as it is.
struct DrawingTools::Look {
  std::optional<QColor> stroke, fill, text; ///< alpha 0: none
  std::optional<qreal> width;
  std::optional<Qt::PenStyle> style;
  std::optional<Qt::BrushStyle> fillStyle;
  std::optional<bool> rounded, sketch, bold;
  std::optional<int> fontSize;
  std::optional<QString> font;

  bool touchesLines() const {
    return stroke || fill || width || style || fillStyle || rounded || sketch;
  }
  bool touchesText() const { return text || fontSize || font || bold; }
};

/// All about an object that edit() may change.
struct DrawingTools::Snapshot {
  struct Part {
    QList<int> path; ///< from the object down to it
    QPen pen;
    QBrush brush;
    qreal corner = 0;
    quint32 sketch = 0;
    QRectF rect;
    QPolygonF polygon;
    QString words;
    QColor text;
    QFont font;
    qreal wrap = 0;
    bool operator==(const Part &o) const {
      return path == o.path && pen == o.pen && brush == o.brush &&
             corner == o.corner && sketch == o.sketch && rect == o.rect &&
             polygon == o.polygon && words == o.words && text == o.text &&
             font == o.font && wrap == o.wrap;
    }
  };
  ItemId id;
  QPointF pos;
  QTransform transform;
  bool connector = false;
  QLineF line; ///< of a connector
  QList<Part> parts;

  bool operator==(const Snapshot &o) const {
    return pos == o.pos && transform == o.transform && line == o.line &&
           parts == o.parts;
  }

  static Snapshot take(QGraphicsItem *item, const ItemStore &store) {
    Snapshot snapshot;
    snapshot.id = store.idForItem(item);
    snapshot.pos = item->pos();
    snapshot.transform = item->transform();
    if (const Attachments::Connector line = Attachments::asConnector(item)) {
      snapshot.connector = true;
      snapshot.line = Attachments::sceneLine(line);
    }
    snapshot.collect(item, {});
    return snapshot;
  }

  void restore(const ItemStore &store) const {
    QGraphicsItem *item = store.item(id);
    if (!item)
      return;
    for (const Part &part : parts) {
      QGraphicsItem *target = item;
      for (int index : part.path)
        target = target ? target->childItems().value(index) : nullptr;
      if (auto *text = dynamic_cast<LatexTextItem *>(target)) {
        text->setFont(part.font);
        text->setTextColor(part.text);
        rewrite(text, part.words);
        text->setWrapWidth(part.wrap);
      } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(target)) {
        line->setPen(part.pen);
        SketchLook::set(line, part.sketch);
      } else if (auto *shape =
                     dynamic_cast<QAbstractGraphicsShapeItem *>(target)) {
        shape->setPen(part.pen);
        shape->setBrush(part.brush);
        SketchLook::set(shape, part.sketch);
        if (auto *box = dynamic_cast<BoxItem *>(shape))
          box->setCornerRadius(part.corner);
        if (auto *rect = dynamic_cast<QGraphicsRectItem *>(shape))
          rect->setRect(part.rect);
        else if (auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(shape))
          ellipse->setRect(part.rect);
        else if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(shape);
                 polygon && !connector)
          polygon->setPolygon(part.polygon);
      }
    }
    if (connector) {
      Attachments::setSceneLine(Attachments::asConnector(item), line);
    } else {
      item->setTransform(transform);
      item->setPos(pos);
    }
  }

private:
  void collect(QGraphicsItem *item, const QList<int> &path) {
    Part part;
    part.path = path;
    part.sketch = SketchLook::seedOf(item);
    if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
      part.words = text->text();
      part.text = text->textColor();
      part.font = text->font();
      part.wrap = text->wrapWidth();
    } else if (auto *line = dynamic_cast<QGraphicsLineItem *>(item)) {
      part.pen = line->pen();
    } else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
      part.pen = shape->pen();
      part.brush = shape->brush();
      part.corner = BoxItem::radiusOf(shape);
      if (auto *rect = dynamic_cast<QGraphicsRectItem *>(shape))
        part.rect = rect->rect();
      else if (auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(shape))
        part.rect = ellipse->rect();
      else if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(shape);
               polygon && !connector)
        part.polygon = polygon->polygon();
    } else if (dynamic_cast<QGraphicsItemGroup *>(item)) {
      const QList<QGraphicsItem *> children = item->childItems();
      for (int i = 0; i < children.size(); ++i)
        collect(children.at(i), path + QList<int>{i});
      return;
    } else {
      return;
    }
    parts.append(part);
  }
};

// ---------------------------------------------------------------------------

DrawingTools::DrawingTools(Canvas *canvas, UndoRedoManager *history)
    : canvas_(canvas), history_(history),
      undo_([history]() { history->undo(); }),
      redo_([history]() { history->redo(); }),
      said_(std::make_shared<QString>()) {
  const auto hear = [said = said_](const QString &message) {
    if (!message.isEmpty())
      *said = message;
  };
  QObject::connect(canvas, &Canvas::statusMessage, canvas, hear);
  QObject::connect(canvas, &Canvas::saveFailed, canvas, hear);
}

void DrawingTools::setInWindow(std::function<void()> undo,
                               std::function<void()> redo) {
  inWindow_ = true;
  undo_ = std::move(undo);
  redo_ = std::move(redo);
}

QJsonArray DrawingTools::catalogue() {
  const QJsonObject file = catalogueFile();
  return expanded(file["tools"], file["shared"].toObject()).toArray();
}

QString DrawingTools::instructions() {
  return catalogueFile()["instructions"].toString();
}

ToolResult DrawingTools::listSymbols() {
  QJsonObject groups;
  QJsonArray architecture, electronics;
  for (const QString &id : diagramElementIds()) {
    const std::unique_ptr<QGraphicsItem> item(createDiagramElement(id));
    (dynamic_cast<ElectronicsElementItem *>(item.get()) ? electronics
                                                        : architecture)
        .append(id);
  }
  return ToolResult::json(
      {{"architecture", architecture}, {"electronics", electronics}});
}

bool DrawingTools::parseColor(const QString &text, QColor *color) {
  const QString name = text.trimmed().toLower();
  *color =
      name == QLatin1String("none") ? QColor(Qt::transparent) : QColor(name);
  return color->isValid();
}

QString DrawingTools::busyReason() const {
  if (QApplication::activeModalWidget())
    return QStringLiteral("a dialog is open in the app");
  if (QApplication::activePopupWidget())
    return QStringLiteral("a menu is open in the app");
  if (canvas_->hasDragInProgress() ||
      QApplication::mouseButtons() != Qt::NoButton)
    return QStringLiteral("the user is drawing or moving something");
  if (canvas_->isTyping())
    return QStringLiteral("the user is typing on the canvas");
  return {};
}

ToolResult DrawingTools::open(const QString &path) {
  const QFileInfo file(path);
  if (!QDir::isAbsolutePath(path))
    return ToolResult::error(QStringLiteral("The path must be absolute."));
  if (!file.isFile())
    return ToolResult::error(QStringLiteral("There is no file %1.").arg(path));
  canvas_->takeProblem();
  const bool project =
      path.endsWith(QLatin1String(".fspd"), Qt::CaseInsensitive);
  const bool opened = project ? canvas_->loadProjectFile(path, false)
                              : canvas_->openImageDocument(path);
  const QString problem = canvas_->takeProblem();
  if (!opened)
    return ToolResult::error(
        problem.isEmpty() ? QStringLiteral("Could not open %1.").arg(path)
                          : problem);
  ToolResult result;
  if (!problem.isEmpty())
    result.addText(problem);
  return result;
}

ToolResult DrawingTools::call(const QString &tool, const QJsonObject &args) {
  said_->clear();
  if (tool == QLatin1String("describe_drawing"))
    return describe(args);
  if (tool == QLatin1String("view_drawing"))
    return view(args);
  if (tool == QLatin1String("save_drawing"))
    return save(args);
  if (tool == QLatin1String("export_animation"))
    return animate(args);
  if (tool == QLatin1String("undo"))
    return undo(args["steps"].toInt(1));
  if (tool == QLatin1String("redo"))
    return redo(args["steps"].toInt(1));

  using Change = ToolResult (DrawingTools::*)(const QJsonObject &);
  static const QHash<QString, Change> changes = {
      {QStringLiteral("draw"), &DrawingTools::draw},
      {QStringLiteral("draw_diagram"), &DrawingTools::drawDiagram},
      {QStringLiteral("edit_objects"), &DrawingTools::edit},
      {QStringLiteral("delete_objects"), &DrawingTools::remove},
      {QStringLiteral("arrange_objects"), &DrawingTools::arrange},
      {QStringLiteral("edit_area"), &DrawingTools::editArea}};
  const Change change = changes.value(tool);
  if (!change)
    return ToolResult::error(QStringLiteral("Unknown tool: %1").arg(tool));
  return asOneStep([&]() { return (this->*change)(args); });
}

ToolResult DrawingTools::asOneStep(const std::function<ToolResult()> &change) {
  canvas_->finishActiveGesture(); // a half-drawn Bezier path of the user's
  canvas_->finishInlineEditing();
  canvas_->beginActionGroup();
  canvas_->actionGroup_->setByAssistant(true);
  const ToolResult result = change();
  canvas_->endActionGroup();
  canvas_->updateTransformHandles();
  return result;
}

void DrawingTools::withSelection(const QList<QGraphicsItem *> &items,
                                 const std::function<void()> &command) {
  ItemStore *store = canvas_->itemStore();
  const auto select = [store](const QList<ItemId> &ids) {
    for (const ItemId &id : ids)
      if (QGraphicsItem *item = store->item(id)) {
        // Only the Select tool makes objects selectable.
        const bool selectable = item->flags() & QGraphicsItem::ItemIsSelectable;
        item->setFlag(QGraphicsItem::ItemIsSelectable);
        item->setSelected(true);
        if (!selectable)
          item->setFlag(QGraphicsItem::ItemIsSelectable, false);
      }
  };
  const auto idsOf = [store](const QList<QGraphicsItem *> &of) {
    QList<ItemId> ids;
    for (QGraphicsItem *item : of)
      ids.append(store->idForItem(item));
    return ids;
  };
  const QList<ItemId> before = idsOf(canvas_->scene_->selectedItems());
  QList<QGraphicsItem *> madeSelectable;
  canvas_->scene_->clearSelection();
  for (QGraphicsItem *item : items) {
    if (!(item->flags() & QGraphicsItem::ItemIsSelectable)) {
      item->setFlag(QGraphicsItem::ItemIsSelectable);
      madeSelectable.append(item);
    }
    item->setSelected(true);
  }
  const QList<ItemId> made = idsOf(madeSelectable);
  command();
  canvas_->scene_->clearSelection();
  for (const ItemId &id : made)
    if (QGraphicsItem *item = store->item(id))
      item->setFlag(QGraphicsItem::ItemIsSelectable, false);
  select(before);
}

// ---------------------------------------------------------------------------
// Finding objects
// ---------------------------------------------------------------------------

QList<QGraphicsItem *> DrawingTools::objects() const {
  return canvas_->documentItems();
}

QString DrawingTools::idOf(QGraphicsItem *item) const {
  // The first eight digits are plenty for one drawing, and cheap to repeat.
  return canvas_->itemStore()->idForItem(item).toString().left(8);
}

QHash<QString, QGraphicsItem *> DrawingTools::objectsById() const {
  QHash<QString, QGraphicsItem *> found;
  for (QGraphicsItem *item : objects())
    found.insert(idOf(item), item);
  return found;
}

QList<QGraphicsItem *> DrawingTools::find(const QJsonArray &ids, bool toChange,
                                          QString *error) const {
  const QHash<QString, QGraphicsItem *> known = objectsById();
  QList<QGraphicsItem *> found;
  for (const QJsonValue &id : ids) {
    QGraphicsItem *item = known.value(id.toString());
    if (!item) {
      *error = QStringLiteral("There is no object %1 (any more). "
                              "describe_drawing lists what there is.")
                   .arg(id.toString());
      return {};
    }
    if (toChange && canvas_->isItemLocked(item)) {
      *error = QStringLiteral("Object %1 is locked; only the user can unlock "
                              "it.")
                   .arg(id.toString());
      return {};
    }
    if (!found.contains(item))
      found.append(item);
  }
  return found;
}

QJsonObject DrawingTools::summary(QGraphicsItem *item,
                                  const QList<QGraphicsItem *> &all,
                                  QGraphicsItem *label) const {
  QJsonObject about{{"id", idOf(item)}, {"type", kindOf(item)}};
  const Attachments::Connector line = Attachments::asConnector(item);
  if (line) {
    const QLineF l = Attachments::sceneLine(line);
    about["points"] = QJsonArray{QJsonArray{rounded(l.x1()), rounded(l.y1())},
                                 QJsonArray{rounded(l.x2()), rounded(l.y2())}};
    const Attachments::Ends ends = Attachments::endsOf(item, all);
    const auto nameEnd = [&](const char *key, QGraphicsItem *shape) {
      if (shape)
        about[QLatin1String(key)] = idOf(shape->topLevelItem());
    };
    nameEnd("from", ends.from);
    nameEnd("to", ends.to);
  } else {
    const QJsonObject place = toJson(frameOf(item));
    for (auto it = place.begin(); it != place.end(); ++it)
      about[it.key()] = it.value();
  }
  if (const auto *text = dynamic_cast<LatexTextItem *>(item)) {
    about["text"] = text->text();
    about["text_color"] = toText(text->textColor());
    about["font_size"] = text->font().pointSize();
    if (text->font().family() != kFont)
      about["font"] = text->font().family();
    if (text->font().bold())
      about["bold"] = true;
  } else if (const auto *path = dynamic_cast<TextOnPathItem *>(item)) {
    about["text"] = path->text();
  } else if (const auto *diagram = dynamic_cast<MermaidTextItem *>(item)) {
    about["text"] = diagram->mermaidCode();
  }
  if (const QString symbol = diagramElementId(item); !symbol.isEmpty()) {
    about["symbol"] = symbol;
    about["label"] = symbolName(item);
  }
  if (const auto *words = dynamic_cast<LatexTextItem *>(label))
    about["label"] = words->text();

  QPen pen(Qt::NoPen);
  if (line)
    pen = line.line->pen();
  else if (const auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item);
           shape && !about.contains("symbol")) {
    pen = shape->pen();
    if (shape->brush().style() != Qt::NoBrush)
      about["fill"] = shape->brush().gradient()
                          ? QStringLiteral("gradient")
                          : toText(shape->brush().color());
    if (isHatched(shape->brush()))
      about["fill_style"] = QStringLiteral("hatched");
    if (BoxItem::radiusOf(item) > 0)
      about["rounded"] = true;
  }
  if (SketchLook::seedOf(line ? line.line : item))
    about["sketch"] = true;
  if (pen.style() != Qt::NoPen) {
    about["stroke"] = toText(pen.color());
    about["stroke_width"] = rounded(pen.widthF());
  }
  if (item->type() == QGraphicsItemGroup::Type && !line)
    about["contains"] = int(item->childItems().size());
  if (canvas_->isItemLocked(item))
    about["locked"] = true;
  return about;
}

// ---------------------------------------------------------------------------
// Looking
// ---------------------------------------------------------------------------

ToolResult DrawingTools::describe(const QJsonObject &args) {
  const QList<QGraphicsItem *> all = objects();
  QHash<QGraphicsItem *, QGraphicsItem *> labels; // owner -> text
  QSet<QGraphicsItem *> isLabel;
  for (QGraphicsItem *item : all)
    if (QGraphicsItem *label = Attachments::labelFor(item, all)) {
      labels.insert(item, label);
      isLabel.insert(label);
    }

  const QRectF region =
      args.contains("region") ? toRect(args["region"].toObject()) : QRectF();
  const bool selectedOnly = args["selected_only"].toBool();
  const int limit = args["limit"].toInt(200), offset = args["offset"].toInt(0);
  QJsonArray listed, selected;
  int matching = 0;
  for (QGraphicsItem *item : all) {
    if (isLabel.contains(item))
      continue;
    QGraphicsItem *label = labels.value(item);
    const bool isSelected =
        item->isSelected() || (label && label->isSelected());
    if (isSelected)
      selected.append(idOf(item));
    if ((selectedOnly && !isSelected) ||
        (!region.isNull() && !item->sceneBoundingRect().intersects(region)))
      continue;
    if (matching++ >= offset && listed.size() < limit)
      listed.append(summary(item, all, label));
  }

  QJsonObject about{{"objects", listed},
                    {"total", matching},
                    {"background", canvas_->backgroundColor().alpha() == 0
                                       ? QStringLiteral("transparent")
                                       : toText(canvas_->backgroundColor())}};
  if (matching > offset + listed.size())
    about["more_from_offset"] = int(offset + listed.size());
  if (canvas_->hasPage())
    about["page"] = toJson(canvas_->scene_->sceneRect());
  const QRectF bounds = Canvas::visibleBounds(all);
  if (!bounds.isNull())
    about["bounds"] = toJson(bounds);
  if (inWindow_) {
    about["selected"] = selected;
    about["user_is_looking_at"] =
        toJson(canvas_->mapToScene(canvas_->viewport()->rect()).boundingRect());
    if (canvas_->hasArea())
      about["user_marked_area"] = toJson(canvas_->area().boundingRect());
  }
  addProblems(about, all);
  return ToolResult::json(about);
}

ToolResult DrawingTools::view(const QJsonObject &args) {
  QRectF area;
  if (args.contains("region")) {
    area = toRect(args["region"].toObject());
  } else if (canvas_->hasPage()) {
    area = canvas_->scene_->sceneRect();
  } else {
    const QList<QGraphicsItem *> all = objects();
    if (all.isEmpty())
      return ToolResult::error(QStringLiteral("The drawing is empty."));
    area = canvas_->documentExportRect(all);
  }
  const qreal longest = qMax(area.width(), area.height());
  const qreal scale = qMin(2.0, args["max_size"].toInt(1200) / longest);
  const QSize size(qMax(1, qRound(area.width() * scale)),
                   qMax(1, qRound(area.height() * scale)));
  QColor background = canvas_->backgroundColor();
  const bool seeThrough = background.alpha() < 255;
  DocumentExporter exporter(canvas_->layerManager(),
                            canvas_->backgroundImageItem(), background);
  QImage picture = exporter.renderImage(area, size, QImage::Format_ARGB32);
  if (seeThrough) {
    QImage onWhite(picture.size(), QImage::Format_RGB32);
    onWhite.fill(Qt::white);
    QPainter(&onWhite).drawImage(0, 0, picture);
    picture = onWhite;
  }
  ToolResult result;
  result.addImage(picture);
  result.addText(
      QStringLiteral("Shows x %1 to %2, y %3 to %4, at %5 picture pixels per "
                     "drawing pixel.%6")
          .arg(rounded(area.left()))
          .arg(rounded(area.right()))
          .arg(rounded(area.top()))
          .arg(rounded(area.bottom()))
          .arg(scale, 0, 'g', 3)
          .arg(seeThrough ? QStringLiteral(" The background is transparent; "
                                           "it is shown white here.")
                          : QString()));
  return result;
}

QString DrawingTools::pathProblem(const QString &path, bool overwrite) const {
  const QFileInfo file(path);
  if (!QDir::isAbsolutePath(path))
    return QStringLiteral("The path must be absolute.");
  if (!file.absoluteDir().exists())
    return QStringLiteral("There is no folder %1.").arg(file.absolutePath());
  if (file.isDir())
    return QStringLiteral("%1 is a folder.").arg(path);
  if (file.exists() && !overwrite && !written_.contains(path))
    return QStringLiteral("%1 exists already. Choose another name, or pass "
                          "overwrite: true if it should be replaced.")
        .arg(path);
  return {};
}

ToolResult DrawingTools::save(const QJsonObject &args) {
  const QString path = QDir::cleanPath(args["path"].toString());
  const ExportFormat format = DocumentExporter::formatForFileName(path);
  if (format == ExportFormat::Unknown && QDir::isAbsolutePath(path))
    return ToolResult::error(
        QStringLiteral("The ending must be one of .fspd, .png, .jpg, .jpeg, "
                       ".webp, .tif, .tiff, .bmp, .pdf or .svg."));
  if (const QString why = pathProblem(path, args["overwrite"].toBool());
      !why.isEmpty())
    return ToolResult::error(why);

  QStringList notes;
  if (format == ExportFormat::Native) {
    // Saving the user's drawing somewhere else is a copy: their own file
    // stays the one that Save writes to.
    const bool copy =
        inWindow_ && path != QDir::cleanPath(canvas_->currentFilePath());
    QString problem;
    bool saved;
    if (copy) {
      ProjectSerializer::SaveOptions options;
      options.backgroundImage = canvas_->backgroundImageItem();
      options.pageFixed = canvas_->hasPage();
      ProjectSerializer::SaveStatus status;
      saved = ProjectSerializer::saveProject(
          path, canvas_->scene_, canvas_->itemStore(), canvas_->layerManager(),
          canvas_->documentRect(), canvas_->backgroundColor(), options,
          &status);
      problem = status.message;
    } else {
      saved = canvas_->saveProjectTo(path, false);
      problem = *said_;
    }
    if (!saved)
      return ToolResult::error(
          QStringLiteral("Could not save %1. %2").arg(path, problem));
  } else {
    DocumentExporter exporter(canvas_->layerManager(),
                              canvas_->backgroundImageItem(),
                              canvas_->backgroundColor());
    exporter.setFallbackRect(canvas_->scene_->sceneRect());
    if (canvas_->hasPage())
      exporter.setPageRect(canvas_->scene_->sceneRect());
    const ExportResult outcome = exporter.exportToFile(path);
    if (!outcome.ok)
      return ToolResult::error(
          QStringLiteral("Could not export %1. %2").arg(path, outcome.error));
    notes = outcome.warnings;
  }
  written_.insert(path);
  QJsonObject about{{"path", path}, {"bytes", QFileInfo(path).size()}};
  if (!notes.isEmpty())
    about["notes"] = QJsonArray::fromStringList(notes);
  addProblems(about, objects());
  return ToolResult::json(about);
}

ToolResult DrawingTools::animate(const QJsonObject &args) {
  if (inWindow_)
    return ToolResult::error(
        QStringLiteral("This would keep the window busy for too long. Save "
                       "the drawing with save_drawing, open that file with "
                       "open_drawing and export the copy."));
  const QString path = QDir::cleanPath(args["path"].toString());
  if (QDir::isAbsolutePath(path) && !AnimationExporter::canWrite(path))
    return ToolResult::error(
        QStringLiteral("The ending must be .mp4, .webm or .gif."));
  if (const QString why = pathProblem(path, args["overwrite"].toBool());
      !why.isEmpty())
    return ToolResult::error(why);
  if (AnimationExporter::encoder().isEmpty())
    return ToolResult::error(
        QStringLiteral("Videos are written with the program ffmpeg, which is "
                       "not installed."));
  const QList<QGraphicsItem *> all = objects();
  if (all.isEmpty())
    return ToolResult::error(QStringLiteral("The drawing is empty."));

  const QJsonArray wanted = args["steps"].toArray();
  QSet<QGraphicsItem *> named;
  for (const QJsonValue &step : wanted) {
    QString unknown; // is reported below, with the number of the step
    for (QGraphicsItem *item :
         find(step.toObject()["ids"].toArray(), false, &unknown))
      named.insert(item);
  }
  // Labels are written right after their shape or line is drawn, unless a step
  // names them: a text inside a box may be meant to come later than the box.
  const auto withLabel = [&all, &named](QGraphicsItem *item) {
    QList<QGraphicsItem *> both{item};
    QGraphicsItem *label = Attachments::labelFor(item, all);
    if (label && !named.contains(label))
      both.append(label);
    return both;
  };
  constexpr qreal kPause = 0.25;
  QList<AnimationStep> steps;
  QSet<QGraphicsItem *> taken;
  qreal now = 0, end = 0;
  for (int i = 0; i < wanted.size(); ++i) {
    const QJsonObject from = wanted.at(i).toObject();
    QString error;
    const QList<QGraphicsItem *> items =
        find(from["ids"].toArray(), false, &error);
    AnimationStep step;
    for (QGraphicsItem *item : items)
      for (QGraphicsItem *part : withLabel(item)) {
        if (taken.contains(part) && error.isEmpty() &&
            !step.items.contains(part))
          error = QStringLiteral("object %1 is in an earlier step already.")
                      .arg(idOf(part));
        if (!step.items.contains(part))
          step.items.append(part);
        taken.insert(part);
      }
    if (!error.isEmpty())
      return ToolResult::error(
          QStringLiteral("steps[%1]: %2").arg(i).arg(error));
    step.start = from["at"].toDouble(now);
    step.seconds =
        from["seconds"].toDouble(AnimationExporter::secondsFor(step.items));
    now = step.start + step.seconds + kPause;
    end = qMax(end, step.start + step.seconds);
    steps.append(step);
  }
  if (wanted.isEmpty())
    for (QGraphicsItem *item : all) {
      if (taken.contains(item))
        continue;
      // A label that lies below its shape waits for it.
      const bool isLabel =
          std::any_of(all.begin(), all.end(), [&](QGraphicsItem *other) {
            return other != item && Attachments::labelFor(other, all) == item;
          });
      if (isLabel)
        continue;
      AnimationStep step;
      step.items = withLabel(item);
      for (QGraphicsItem *part : std::as_const(step.items))
        taken.insert(part);
      step.start = now;
      step.seconds = AnimationExporter::secondsFor(step.items);
      now += step.seconds + kPause;
      end = step.start + step.seconds;
      steps.append(step);
    }

  constexpr qreal kLongest = 1800;
  const qreal seconds = end + args["hold"].toDouble(2);
  if (seconds > kLongest)
    return ToolResult::error(QStringLiteral("That would be %1 seconds long; "
                                            "the most is %2.")
                                 .arg(qRound(seconds))
                                 .arg(kLongest));
  const QRectF area = canvas_->hasPage() ? canvas_->scene_->sceneRect()
                                         : canvas_->documentExportRect(all);
  const qreal scale =
      args.contains("width") ? args["width"].toDouble() / area.width() : 1.0;
  const QSize size = (area.size() * scale).toSize();
  if (qMax(size.width(), size.height()) > 4096)
    return ToolResult::error(
        QStringLiteral("The picture would be %1 x %2 pixels; the most is 4096. "
                       "Give a smaller width.")
            .arg(size.width())
            .arg(size.height()));
  AnimationExporter exporter(DocumentExporter(canvas_->layerManager(),
                                              canvas_->backgroundImageItem(),
                                              canvas_->backgroundColor()),
                             area, size);
  exporter.setSteps(steps);
  const ExportResult outcome =
      exporter.write(path, args["fps"].toInt(30), seconds);
  if (!outcome.ok)
    return ToolResult::error(
        QStringLiteral("Could not export %1. %2").arg(path, outcome.error));
  written_.insert(path);
  QJsonArray times;
  for (const AnimationStep &step : std::as_const(steps))
    times.append(QJsonObject{
        {"from", std::round(step.start * 100) / 100},
        {"to", std::round((step.start + step.seconds) * 100) / 100}});
  QJsonObject about{{"path", path},
                    {"bytes", QFileInfo(path).size()},
                    {"seconds", std::round(seconds * 100) / 100},
                    {"steps", times}};
  if (!outcome.warnings.isEmpty())
    about["notes"] = QJsonArray::fromStringList(outcome.warnings);
  return ToolResult::json(about);
}

// ---------------------------------------------------------------------------
// Making things
// ---------------------------------------------------------------------------

QColor DrawingTools::ink() const {
  const QColor ground = canvas_->backgroundColor();
  return ground.alpha() > 96 && qGray(ground.rgb()) < 110 ? Qt::white
                                                          : Qt::black;
}

QString DrawingTools::parseLook(const QJsonObject &from, Look *look) {
  const auto color = [&](const char *key, std::optional<QColor> &into) {
    const QJsonValue value = from[QLatin1String(key)];
    if (value.isUndefined())
      return true;
    QColor parsed;
    if (!parseColor(value.toString(), &parsed))
      return false;
    into = parsed;
    return true;
  };
  for (const auto &[key, into] :
       {std::pair<const char *, std::optional<QColor> *>{"stroke",
                                                         &look->stroke},
        {"fill", &look->fill},
        {"text_color", &look->text}})
    if (!color(key, *into))
      return QStringLiteral("%1 \"%2\" is not a colour. Use a name such as "
                            "\"tomato\", #rrggbb, #aarrggbb or \"none\".")
          .arg(QLatin1String(key), from[QLatin1String(key)].toString());
  if (from.contains("stroke_width"))
    look->width = from["stroke_width"].toDouble();
  if (from.contains("stroke_style")) {
    const QString style = from["stroke_style"].toString();
    look->style = style == QLatin1String("dashed")   ? Qt::DashLine
                  : style == QLatin1String("dotted") ? Qt::DotLine
                                                     : Qt::SolidLine;
  }
  if (from.contains("fill_style")) {
    const QString style = from["fill_style"].toString();
    look->fillStyle = style == QLatin1String("hatched") ? Qt::BDiagPattern
                      : style == QLatin1String("cross_hatched")
                          ? Qt::DiagCrossPattern
                          : Qt::SolidPattern;
  }
  if (from.contains("rounded"))
    look->rounded = from["rounded"].toBool();
  if (from.contains("sketch"))
    look->sketch = from["sketch"].toBool();
  if (from.contains("font_size"))
    look->fontSize = from["font_size"].toInt();
  if (from.contains("bold"))
    look->bold = from["bold"].toBool();
  if (from.contains("font")) {
    const QString name = from["font"].toString();
    look->font = name.compare(kFont, Qt::CaseInsensitive) == 0
                     ? kFont
                     : installedFont(name);
    if (look->font->isEmpty())
      return QStringLiteral("there is no font \"%1\" on this computer.")
          .arg(name);
  }
  return {};
}

void DrawingTools::applyLook(QGraphicsItem *item, const Look &look) {
  if (auto *text = dynamic_cast<LatexTextItem *>(item)) {
    if (look.text)
      text->setTextColor(*look.text);
    QFont font = text->font();
    if (look.fontSize)
      font.setPointSize(*look.fontSize);
    if (look.font)
      font.setFamilies({*look.font});
    if (look.bold)
      font.setBold(*look.bold);
    text->setFont(font);
    return;
  }
  if (dynamic_cast<QGraphicsItemGroup *>(item)) {
    for (QGraphicsItem *child : item->childItems())
      applyLook(child, look);
    return;
  }
  auto *line = dynamic_cast<QGraphicsLineItem *>(item);
  auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item);
  if (!line && !shape)
    return;
  // The head of an arrow is solid and has the colour of its line.
  const bool head = dynamic_cast<QGraphicsPolygonItem *>(item) &&
                    item->parentItem() &&
                    Attachments::asConnector(item->parentItem()).head == item;
  QPen pen = line ? line->pen() : shape->pen();
  if (look.stroke) {
    if (look.stroke->alpha() == 0) {
      pen.setStyle(Qt::NoPen);
    } else {
      if (pen.style() == Qt::NoPen)
        pen.setStyle(Qt::SolidLine);
      pen.setColor(*look.stroke);
    }
  }
  if (look.width)
    pen.setWidthF(*look.width);
  if (look.style && !head && pen.style() != Qt::NoPen)
    Tool::applyStrokeStyle(pen, *look.style);
  if (look.sketch)
    SketchLook::set(item, *look.sketch ? SketchLook::seedFor(item) : 0);
  if (line) {
    line->setPen(pen);
    return;
  }
  shape->setPen(pen);
  if (head) {
    if (look.stroke)
      shape->setBrush(*look.stroke);
  } else if (!dynamic_cast<QGraphicsPathItem *>(shape)) {
    // (Lines drawn by hand have no inside.)
    QBrush brush = shape->brush();
    if (look.fill)
      brush = look.fill->alpha() == 0
                  ? QBrush(Qt::NoBrush)
                  : QBrush(*look.fill,
                           isHatched(brush) ? brush.style() : Qt::SolidPattern);
    if (look.fillStyle && brush.style() != Qt::NoBrush)
      brush = QBrush(brush.color(), *look.fillStyle);
    shape->setBrush(brush);
  }
  if (auto *box = dynamic_cast<BoxItem *>(shape); box && look.rounded)
    box->setCornerRadius(*look.rounded ? BoxItem::kRounded : 0);
}

void DrawingTools::addProblems(QJsonObject &reply,
                               const QList<QGraphicsItem *> &changed) const {
  const QStringList found = LayoutCheck::problems(
      objects(), changed,
      canvas_->hasPage() ? canvas_->scene_->sceneRect() : QRectF(),
      [this](QGraphicsItem *item) {
        return QStringLiteral("%1 %2").arg(kindOf(item), idOf(item));
      });
  if (!found.isEmpty())
    reply["problems"] = QJsonArray::fromStringList(found);
}

QRectF DrawingTools::roomForLabel(const QString &type, const QRectF &box,
                                  const QString &words, const QFont &font,
                                  const Look &look) {
  LatexTextItem probe;
  probe.setFont(font);
  probe.setText(words);
  applyLook(&probe, look);
  return LayoutCheck::roomFor(type, box, probe);
}

QGraphicsItem *DrawingTools::add(QGraphicsItem *item) {
  item->setFlags(QGraphicsItem::ItemIsSelectable |
                 QGraphicsItem::ItemIsMovable);
  if (!item->scene())
    canvas_->scene_->addItem(item);
  canvas_->addDrawAction(item);
  return item;
}

QGraphicsItem *DrawingTools::addShape(const QString &type, const QRectF &rect,
                                      const Look &look) {
  QAbstractGraphicsShapeItem *shape;
  if (type == QLatin1String("ellipse"))
    shape = new QGraphicsEllipseItem(rect);
  else if (type == QLatin1String("diamond"))
    shape = new QGraphicsPolygonItem(diamond(rect));
  else
    shape = new BoxItem(rect);
  shape->setPen(
      QPen(ink(), kLineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  applyLook(shape, look);
  return add(shape);
}

QGraphicsItem *DrawingTools::addConnector(const QLineF &line, bool head,
                                          const Look &look) {
  const QPen pen(ink(), kLineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  if (!head) {
    auto *plain = new Attachments::PlainLine(line);
    plain->setPen(pen);
    applyLook(plain, look);
    return add(plain);
  }
  const qreal size = qMax(10.0, look.width.value_or(kLineWidth) * 4);
  const double angle = std::atan2(line.dy(), line.dx());
  const auto corner = [&](double turn) {
    return line.p2() -
           QPointF(std::cos(angle + turn), std::sin(angle + turn)) * size;
  };
  auto *shaft = new QGraphicsLineItem(line);
  shaft->setPen(pen);
  auto *tip = new QGraphicsPolygonItem(
      QPolygonF({line.p2(), corner(-M_PI / 6), corner(M_PI / 6)}));
  tip->setPen(pen);
  tip->setBrush(pen.color());
  auto *arrow = new Attachments::ArrowGroup();
  arrow->addToGroup(shaft);
  arrow->addToGroup(tip);
  applyLook(arrow, look);
  return add(arrow);
}

void DrawingTools::settleLineLabels(
    const QList<QGraphicsItem *> &connectors) const {
  const QList<QGraphicsItem *> all = objects();
  for (QGraphicsItem *item : connectors) {
    const Attachments::Connector line = Attachments::asConnector(item);
    Attachments::placeLineLabel(Attachments::lineLabel(line, all), line, all);
  }
}

void DrawingTools::placeLabel(QGraphicsItem *label,
                              QGraphicsItem *owner) const {
  if (const Attachments::Connector line = Attachments::asConnector(owner)) {
    Attachments::placeLineLabel(label, line, objects());
    return;
  }
  if (auto *text = dynamic_cast<LatexTextItem *>(label))
    text->setWrapWidth(Attachments::labelRoom(owner));
  Attachments::centreOn(label, owner);
}

QGraphicsItem *DrawingTools::addLabel(QGraphicsItem *owner,
                                      const QString &words, const Look &look) {
  auto *text = new LatexTextItem();
  text->setFont(QFont(kFont, kTextSize));
  QColor color = ink();
  if (const auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(owner);
      shape && shape->brush().style() != Qt::NoBrush &&
      !isHatched(shape->brush()) && shape->brush().color().alpha() > 96)
    color = qGray(shape->brush().color().rgb()) > 140 ? Qt::black : Qt::white;
  text->setTextColor(color);
  text->setText(words);
  applyLook(text, look);
  if (Attachments::asConnector(owner))
    text->setData(AppConstants::LineLabelDataKey, true);
  placeLabel(text, owner);
  add(text);
  text->setProperty("editUndoText", words);
  return text;
}

void DrawingTools::showUser(const QRectF &area) {
  if (!inWindow_)
    return;
  const QRectF visible =
      canvas_->mapToScene(canvas_->viewport()->rect()).boundingRect();
  if (!visible.intersects(area))
    canvas_->revealRect(area);
}

ToolResult DrawingTools::draw(const QJsonObject &args) {
  if (!canvas_->activeLayerAcceptsNewItems())
    return ToolResult::error(*said_);
  const QHash<QString, QGraphicsItem *> known = objectsById();
  const QJsonArray wanted = args["objects"].toArray();

  // Check everything before drawing anything.
  struct Planned {
    QJsonObject from;
    QString type;
    Look look;
    QPolygonF points;
    QImage image;
  };
  QList<Planned> plan;
  QHash<QString, QString> shapeTypes; // by key
  for (int i = 0; i < wanted.size(); ++i) {
    Planned one;
    one.from = wanted.at(i).toObject();
    one.type = one.from["type"].toString();
    one.points = toPoints(one.from["points"]);
    const auto fail = [i, &one](const QString &why) {
      return ToolResult::error(QStringLiteral("objects[%1] (%2): %3 Nothing "
                                              "was drawn.")
                                   .arg(i)
                                   .arg(one.type, why));
    };
    const auto lacks = [&one](std::initializer_list<const char *> keys) {
      QStringList missing;
      for (const char *key : keys)
        if (!one.from.contains(QLatin1String(key)))
          missing.append(QLatin1String(key));
      return missing.join(QStringLiteral(", "));
    };
    if (const QString why = parseLook(one.from, &one.look); !why.isEmpty())
      return fail(why);

    QString missing;
    const bool isLine =
        one.type == QLatin1String("line") || one.type == QLatin1String("arrow");
    const bool isShape = one.type == QLatin1String("rectangle") ||
                         one.type == QLatin1String("ellipse") ||
                         one.type == QLatin1String("diamond");
    if (isShape) {
      missing = lacks({"x", "y", "width", "height"});
    } else if (one.type == QLatin1String("text")) {
      missing = lacks({"x", "y", "text"});
      if (missing.isEmpty() && one.from["text"].toString().trimmed().isEmpty())
        return fail(QStringLiteral("text is empty."));
    } else if (one.type == QLatin1String("symbol")) {
      missing = lacks({"x", "y", "symbol"});
      if (missing.isEmpty() &&
          !diagramElementIds().contains(one.from["symbol"].toString()))
        return fail(QStringLiteral("there is no symbol \"%1\"; see "
                                   "list_symbols.")
                        .arg(one.from["symbol"].toString()));
    } else if (one.type == QLatin1String("image")) {
      missing = lacks({"x", "y", "path"});
      if (missing.isEmpty()) {
        QImageReader reader(one.from["path"].toString());
        reader.setAutoTransform(true);
        one.image = reader.read();
        if (one.image.isNull())
          return fail(
              QStringLiteral("could not read %1: %2.")
                  .arg(one.from["path"].toString(), reader.errorString()));
        one.image.setDevicePixelRatio(1);
      }
    } else if (isLine &&
               (one.from.contains("from") || one.from.contains("to"))) {
      missing = lacks({"from", "to"});
      for (const char *end : {"from", "to"}) {
        const QString name = one.from[QLatin1String(end)].toString();
        if (!missing.isEmpty() || shapeTypes.contains(name))
          continue;
        QGraphicsItem *shape = known.value(name);
        if (!shape || !Attachments::isShape(shape))
          return fail(QStringLiteral("%1 names \"%2\", which is no shape drawn "
                                     "before it.")
                          .arg(QLatin1String(end), name));
      }
      if (missing.isEmpty() && one.from["from"] == one.from["to"])
        return fail(QStringLiteral("it cannot join a shape to itself."));
    } else {
      missing = lacks({"points"});
      if (one.type == QLatin1String("polygon") && one.points.size() < 3 &&
          missing.isEmpty())
        return fail(QStringLiteral("a polygon needs at least 3 points."));
      if (one.type == QLatin1String("arrow") && one.points.size() != 2 &&
          missing.isEmpty())
        return fail(QStringLiteral("an arrow has 2 points: tail and tip."));
      if (one.from.contains("label") && missing.isEmpty() &&
          (one.type == QLatin1String("curve") ||
           (one.type == QLatin1String("line") && one.points.size() > 2)))
        return fail(QStringLiteral("only straight lines have labels; add a "
                                   "text instead."));
    }
    if (!missing.isEmpty())
      return fail(QStringLiteral("it needs %1.").arg(missing));
    if (const QString key = one.from["key"].toString(); !key.isEmpty()) {
      if (shapeTypes.contains(key))
        return fail(QStringLiteral("the key \"%1\" is used twice.").arg(key));
      if (isShape || one.type == QLatin1String("polygon") ||
          one.type == QLatin1String("symbol"))
        shapeTypes.insert(key, one.type);
    }
    plan.append(one);
  }

  QHash<QString, QGraphicsItem *> byKey;
  QJsonArray made;
  QRectF area;
  QList<QGraphicsItem *> written; // arrows with words on them
  QList<QGraphicsItem *> fresh;
  QStringList notes;
  for (const Planned &one : std::as_const(plan)) {
    const QPointF corner(one.from["x"].toDouble(), one.from["y"].toDouble());
    const QString label = one.from["label"].toString();
    bool labelled = false; // it carries its label itself
    QGraphicsItem *item = nullptr;
    if (one.type == QLatin1String("text")) {
      auto *text = new LatexTextItem();
      text->setFont(QFont(kFont, kTextSize));
      text->setTextColor(one.look.stroke.value_or(ink()));
      const QString words = one.from["text"].toString();
      text->setText(words);
      applyLook(text, one.look);
      if (one.from.contains("width"))
        text->setWrapWidth(one.from["width"].toDouble());
      // The place is that of the words: the item has a margin around them.
      QPointF anchor = text->visibleRect().topLeft();
      const QString align = one.from["align"].toString();
      if (align == QLatin1String("center"))
        anchor.setX(text->visibleCentre().x());
      else if (align == QLatin1String("right"))
        anchor.setX(text->visibleRect().right());
      text->setPos(corner - anchor);
      item = add(text);
      text->setProperty("editUndoText", words);
      labelled = true;
    } else if (one.type == QLatin1String("symbol")) {
      item = createDiagramElement(one.from["symbol"].toString());
      const QRectF own = item->boundingRect();
      const qreal width = one.from["width"].toDouble(own.width()),
                  height = one.from["height"].toDouble(own.height());
      if (one.from.contains("width") || one.from.contains("height"))
        item->setTransform(
            QTransform::fromScale(width / own.width(), height / own.height()));
      item->setPos(corner - item->transform().map(own.topLeft()));
      if (!label.isEmpty()) {
        if (auto *arch = dynamic_cast<ArchitectureElementItem *>(item))
          arch->setLabel(label);
        else if (auto *part = dynamic_cast<ElectronicsElementItem *>(item))
          part->setLabel(label);
      }
      add(item);
      labelled = true;
    } else if (one.type == QLatin1String("image")) {
      const QSizeF own = one.image.size();
      qreal sx = one.from["width"].toDouble() / own.width(),
            sy = one.from["height"].toDouble() / own.height();
      if (sx == 0 && sy == 0)
        sx = sy = 1;
      else if (sx == 0 || sy == 0)
        sx = sy = qMax(sx, sy); // keeps its proportions
      item = canvas_->addImageItem(one.image, nullptr);
      item->setTransform(QTransform::fromScale(sx, sy));
      item->setPos(corner);
      add(item);
      labelled = true;
    } else if (one.type == QLatin1String("line") ||
               one.type == QLatin1String("arrow")) {
      const bool head = one.type == QLatin1String("arrow");
      if (one.from.contains("from")) {
        const auto shape = [&](const char *end) {
          const QString name = one.from[QLatin1String(end)].toString();
          return byKey.value(name, known.value(name));
        };
        item =
            addConnector(between(shape("from"), shape("to")), head, one.look);
      } else if (one.points.size() == 2) {
        item = addConnector(QLineF(one.points.at(0), one.points.at(1)), head,
                            one.look);
      }
    }
    if (!item && one.type != QLatin1String("polygon") &&
        !one.points.isEmpty()) {
      QPainterPath path;
      if (one.type == QLatin1String("curve"))
        path = curveThrough(one.points);
      else
        path.addPolygon(one.points);
      auto *curve = new QGraphicsPathItem(path);
      curve->setPen(
          QPen(ink(), kLineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      curve->setData(AppConstants::CurveDataKey, true);
      applyLook(curve, one.look);
      item = add(curve);
    } else if (!item && one.type == QLatin1String("polygon")) {
      auto *polygon = new QGraphicsPolygonItem(one.points);
      polygon->setPen(
          QPen(ink(), kLineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      applyLook(polygon, one.look);
      item = add(polygon);
    } else if (!item) {
      QRectF box = toRect(one.from);
      if (!label.trimmed().isEmpty()) {
        const QRectF room = roomForLabel(one.type, box, label,
                                         QFont(kFont, kTextSize), one.look);
        if (room != box.normalized()) {
          notes << grownNote(one.type, label, box, room);
          box = room;
        }
      }
      item = addShape(one.type, box, one.look);
    }
    if (!label.trimmed().isEmpty() && !labelled) {
      addLabel(item, label, one.look);
      if (Attachments::asConnector(item))
        written.append(item);
    }

    const QString key = one.from["key"].toString();
    if (!key.isEmpty())
      byKey.insert(key, item);
    QJsonObject about{{"id", idOf(item)}, {"type", one.type}};
    if (!key.isEmpty())
      about["key"] = key;
    const QJsonObject place = toJson(frameOf(item));
    for (auto it = place.begin(); it != place.end(); ++it)
      about[it.key()] = it.value();
    made.append(about);
    fresh.append(item);
    area |= item->sceneBoundingRect();
  }
  settleLineLabels(written);
  showUser(area);
  QJsonObject reply{{"drawn", made}};
  if (!notes.isEmpty())
    reply["notes"] = QJsonArray::fromStringList(notes);
  addProblems(reply, fresh);
  return ToolResult::json(reply);
}

ToolResult DrawingTools::drawDiagram(const QJsonObject &args) {
  if (!canvas_->activeLayerAcceptsNewItems())
    return ToolResult::error(*said_);
  if (args.contains("x") != args.contains("y"))
    return ToolResult::error(QStringLiteral("Give both x and y, or neither."));

  struct Node {
    QString key, label, shape, symbol;
    Look look;
    QSizeF size;
  };
  struct Edge {
    int from, to;
    QString label;
    bool head;
    Look look;
    qreal aside = 0;
  };
  QList<Node> nodes;
  QHash<QString, int> index;
  const auto measured = [](const QString &words, const Look &look, qreal wrap) {
    LatexTextItem text;
    text.setFont(QFont(kFont, kTextSize));
    text.setText(words);
    applyLook(&text, look);
    if (wrap > 0 && text.boundingRect().width() > wrap)
      text.setWrapWidth(wrap);
    return text.boundingRect().size();
  };
  for (const QJsonValue &value : args["nodes"].toArray()) {
    const QJsonObject from = value.toObject();
    Node node;
    node.key = from["key"].toString();
    node.label = from["label"].toString(node.key);
    node.symbol = from["symbol"].toString();
    node.shape = from["shape"].toString(node.symbol.isEmpty()
                                            ? QStringLiteral("rectangle")
                                            : QStringLiteral("symbol"));
    const auto fail = [&node](const QString &why) {
      return ToolResult::error(QStringLiteral("Node \"%1\": %2 Nothing was "
                                              "drawn.")
                                   .arg(node.key, why));
    };
    if (index.contains(node.key))
      return fail(QStringLiteral("this key is used twice."));
    if (const QString why = parseLook(from, &node.look); !why.isEmpty())
      return fail(why);
    if (node.shape == QLatin1String("symbol")) {
      const std::unique_ptr<QGraphicsItem> symbol(
          createDiagramElement(node.symbol));
      if (!symbol)
        return fail(QStringLiteral("there is no symbol \"%1\"; see "
                                   "list_symbols.")
                        .arg(node.symbol));
      node.size = symbol->boundingRect().size();
    } else {
      // Room for the words, by how much of the shape a label may use.
      const QSizeF words = measured(node.label, node.look, 230);
      const qreal w = words.width() + 8, h = words.height();
      if (node.shape == QLatin1String("diamond")) {
        node.size = {qMax(130.0, w / 0.6), 0};
        node.size.setHeight(qMax(80.0, h / (1 - w / node.size.width()) * 1.05));
      } else if (node.shape == QLatin1String("ellipse")) {
        node.size = {qMax(120.0, w / 0.72), qMax(60.0, h / 0.66)};
      } else {
        node.size = {qMax(120.0, w / 0.88), qMax(56.0, h + 24)};
      }
    }
    index.insert(node.key, int(nodes.size()));
    nodes.append(node);
  }
  // Boxes of one size look calmer, unless one is much larger.
  QSizeF largest;
  for (const Node &node : std::as_const(nodes))
    if (node.shape == QLatin1String("rectangle"))
      largest = largest.expandedTo(node.size);
  for (Node &node : nodes) {
    if (node.shape == QLatin1String("rectangle")) {
      if (largest.width() <= 1.6 * node.size.width())
        node.size.setWidth(largest.width());
      if (largest.height() <= 1.6 * node.size.height())
        node.size.setHeight(largest.height());
    }
    if (node.shape != QLatin1String("symbol"))
      node.size = QSizeF(std::ceil(node.size.width() / 10) * 10,
                         std::ceil(node.size.height() / 10) * 10);
  }

  QList<Edge> edges;
  QHash<QPair<int, int>, QList<int>> parallel;
  for (const QJsonValue &value : args["edges"].toArray()) {
    const QJsonObject from = value.toObject();
    Edge edge{index.value(from["from"].toString(), -1),
              index.value(from["to"].toString(), -1),
              from["label"].toString(),
              from["arrow"].toBool(true),
              {}};
    const QString name =
        QStringLiteral("Edge %1 -> %2: ")
            .arg(from["from"].toString(), from["to"].toString());
    if (edge.from < 0 || edge.to < 0)
      return ToolResult::error(
          name + QStringLiteral("there is no node \"%1\". Nothing was drawn.")
                     .arg(from[edge.from < 0 ? "from" : "to"].toString()));
    if (edge.from == edge.to)
      return ToolResult::error(
          name + QStringLiteral("a node cannot lead to itself here; say it in "
                                "its label. Nothing was drawn."));
    if (const QString why = parseLook(from, &edge.look); !why.isEmpty())
      return ToolResult::error(name + why);
    parallel[qMakePair(qMin(edge.from, edge.to), qMax(edge.from, edge.to))]
        .append(int(edges.size()));
    edges.append(edge);
  }
  for (const QList<int> &same : std::as_const(parallel))
    for (int i = 0; i < same.size(); ++i) {
      Edge &edge = edges[same.at(i)];
      const qreal aside = (i - (same.size() - 1) / 2.0) * 26;
      // Sides are seen along each arrow, which may run either way.
      edge.aside = edge.from < edge.to ? aside : -aside;
    }

  QList<DiagramLayout::Node> boxes;
  for (const Node &node : std::as_const(nodes))
    boxes.append({node.size, QPointF()});
  QList<DiagramLayout::Edge> arrows;
  for (const Edge &edge : std::as_const(edges))
    arrows.append(
        {edge.from, edge.to,
         edge.label.isEmpty() ? QSizeF() : measured(edge.label, edge.look, 0)});
  DiagramLayout::Options options;
  options.direction = directionFrom(args["direction"].toString());
  const QList<QPointF> centres = DiagramLayout::place(boxes, arrows, options);
  QRectF extent;
  const auto placed = [&](int i) {
    return QRectF(
        centres.at(i) -
            QPointF(nodes.at(i).size.width(), nodes.at(i).size.height()) / 2,
        nodes.at(i).size);
  };
  for (int i = 0; i < nodes.size(); ++i)
    extent |= placed(i);

  // Where it goes: as told, or in view if there is nothing yet, or else to
  // the right of what is there.
  QPointF corner(args["x"].toDouble(), args["y"].toDouble());
  if (!args.contains("x")) {
    const QRectF drawn = Canvas::visibleBounds(objects());
    if (canvas_->hasPage())
      corner = canvas_->scene_->sceneRect().center() - extent.center() +
               extent.topLeft();
    else if (!drawn.isNull())
      corner = QPointF(drawn.right() + 80, drawn.top());
    else if (inWindow_)
      corner = canvas_->mapToScene(canvas_->viewport()->rect().center()) -
               extent.center() + extent.topLeft();
  }
  const QPointF shift = (corner - extent.topLeft()).toPoint();

  QList<QGraphicsItem *> items;
  QJsonArray madeNodes, madeEdges;
  for (int i = 0; i < nodes.size(); ++i) {
    const Node &node = nodes.at(i);
    const QRectF place = placed(i).translated(shift);
    QGraphicsItem *item;
    if (node.shape == QLatin1String("symbol")) {
      item = createDiagramElement(node.symbol);
      item->setPos(place.topLeft() - item->boundingRect().topLeft());
      if (auto *arch = dynamic_cast<ArchitectureElementItem *>(item))
        arch->setLabel(node.label);
      else if (auto *part = dynamic_cast<ElectronicsElementItem *>(item))
        part->setLabel(node.label);
      add(item);
    } else {
      item = addShape(node.shape, place, node.look);
      if (!node.label.trimmed().isEmpty())
        addLabel(item, node.label, node.look);
    }
    items.append(item);
    QJsonObject about = toJson(place);
    about["id"] = idOf(item);
    about["key"] = node.key;
    madeNodes.append(about);
  }
  QList<QGraphicsItem *> written;
  for (const Edge &edge : std::as_const(edges)) {
    QGraphicsItem *item = addConnector(
        between(items.at(edge.from), items.at(edge.to), edge.aside), edge.head,
        edge.look);
    if (!edge.label.trimmed().isEmpty()) {
      addLabel(item, edge.label, edge.look);
      written.append(item);
    }
    madeEdges.append(QJsonObject{{"id", idOf(item)},
                                 {"from", nodes.at(edge.from).key},
                                 {"to", nodes.at(edge.to).key}});
  }
  settleLineLabels(written);
  const QRectF area = extent.translated(shift);
  showUser(area);
  QJsonObject about{
      {"bounds", toJson(area)}, {"nodes", madeNodes}, {"edges", madeEdges}};
  addProblems(about, items + written);
  if (canvas_->hasPage() && !canvas_->scene_->sceneRect().contains(area))
    about["note"] = QStringLiteral("The diagram is larger than the page and "
                                   "will be cut off when exported.");
  return ToolResult::json(about);
}

// ---------------------------------------------------------------------------
// Changing things
// ---------------------------------------------------------------------------

void DrawingTools::recordChange(const Snapshot &before) {
  ItemStore *store = canvas_->itemStore();
  QGraphicsItem *item = store->item(before.id);
  if (!item)
    return;
  const Snapshot after = Snapshot::take(item, *store);
  if (after == before)
    return;
  const QPointer<ItemStore> guard = store;
  canvas_->addAction(std::make_unique<CallbackAction>(
      QStringLiteral("Change"),
      [guard, before]() {
        if (guard)
          before.restore(*guard);
      },
      [guard, after]() {
        if (guard)
          after.restore(*guard);
      }));
}

ToolResult DrawingTools::edit(const QJsonObject &args) {
  const QJsonArray wanted = args["changes"].toArray();
  const QList<QGraphicsItem *> all = objects();
  const QHash<QString, QGraphicsItem *> known = objectsById();
  ItemStore *store = canvas_->itemStore();

  struct Planned {
    QJsonObject from;
    QGraphicsItem *item;
    Look look;
    bool moves = false;
    QGraphicsItem *start = nullptr, *end = nullptr;
    ItemId label; ///< known by where it is, so noted before anything moves
  };
  QList<Planned> plan;
  QStringList notes;
  for (int i = 0; i < wanted.size(); ++i) {
    Planned one;
    one.from = wanted.at(i).toObject();
    const auto fail = [i](const QString &why) {
      return ToolResult::error(QStringLiteral("changes[%1]: %2 Nothing was "
                                              "changed.")
                                   .arg(i)
                                   .arg(why));
    };
    QString error;
    const QList<QGraphicsItem *> found =
        find(QJsonArray{one.from["id"]}, true, &error);
    if (found.isEmpty())
      return fail(error);
    one.item = found.first();
    if (const QString why = parseLook(one.from, &one.look); !why.isEmpty())
      return fail(why);
    const bool isLine = bool(Attachments::asConnector(one.item));
    const bool isText = dynamic_cast<LatexTextItem *>(one.item);
    if (one.from.contains("text") && !isText)
      return fail(QStringLiteral("only text objects have text; use label."));
    if (isText && one.from.contains("text") &&
        one.from["text"].toString().trimmed().isEmpty())
      return fail(QStringLiteral("text must not be empty; use delete_objects "
                                 "to remove it."));
    if (one.from.contains("label") && !isLine &&
        !Attachments::isShape(one.item) && symbolName(one.item).isNull())
      return fail(QStringLiteral("a %1 has no label.").arg(kindOf(one.item)));
    if (!isLine && (one.from.contains("from") || one.from.contains("to")))
      return fail(QStringLiteral("only straight lines and arrows have from "
                                 "and to."));
    if (isLine && (one.from.contains("width") || one.from.contains("height")))
      return fail(QStringLiteral("a line has no width and height; use from "
                                 "and to, or x and y to move it."));
    for (const auto &[key, end] :
         {std::pair<const char *, QGraphicsItem **>{"from", &one.start},
          {"to", &one.end}}) {
      if (!one.from.contains(QLatin1String(key)))
        continue;
      *end = known.value(one.from[QLatin1String(key)].toString());
      if (!*end || !Attachments::isShape(*end))
        return fail(QStringLiteral("%1 must be the id of a shape.")
                        .arg(QLatin1String(key)));
    }
    if (isLine && one.start && one.start == one.end)
      return fail(QStringLiteral("it cannot join a shape to itself."));
    one.moves = one.from.contains("x") || one.from.contains("y") ||
                one.from.contains("width") || one.from.contains("height") ||
                one.start || one.end;
    if (QGraphicsItem *label = Attachments::labelFor(one.item, all))
      one.label = store->idForItem(label);

    // A shape that would be too small for its words is made larger.
    const QString type = kindOf(one.item);
    const bool fits = type == QLatin1String("rectangle") ||
                      type == QLatin1String("ellipse") ||
                      type == QLatin1String("diamond");
    bool refit = false;
    for (const char *key :
         {"label", "width", "height", "font", "font_size", "bold"})
      refit = refit || one.from.contains(QLatin1String(key));
    if (fits && refit &&
        one.item->sceneTransform().type() <= QTransform::TxTranslate) {
      const auto *label =
          dynamic_cast<LatexTextItem *>(Attachments::labelFor(one.item, all));
      const QString words = one.from.contains("label")
                                ? one.from["label"].toString()
                            : label ? label->text()
                                    : QString();
      const QRectF frame = frameOf(one.item);
      const QRectF asked(one.from["x"].toDouble(frame.x()),
                         one.from["y"].toDouble(frame.y()),
                         one.from["width"].toDouble(frame.width()),
                         one.from["height"].toDouble(frame.height()));
      if (!words.trimmed().isEmpty()) {
        const QRectF room = roomForLabel(
            type, asked, words, label ? label->font() : QFont(kFont, kTextSize),
            one.look);
        if (room != asked.normalized()) {
          notes << grownNote(type, words, asked, room);
          one.from["x"] = room.x();
          one.from["y"] = room.y();
          one.from["width"] = room.width();
          one.from["height"] = room.height();
          one.moves = true;
        }
      }
    }
    plan.append(one);
  }

  // Places first, with everything that hangs on what moves.
  QList<QGraphicsItem *> moving;
  for (const Planned &one : std::as_const(plan))
    if (one.moves && !moving.contains(one.item))
      moving.append(one.item);
  if (!moving.isEmpty()) {
    Attachments::Session follow(moving, all, store, canvas_->lockCheck());
    // Lines that are told to join other shapes do so at the end, when all
    // shapes are in place.
    for (const bool lines : {false, true}) {
      for (const Planned &one : std::as_const(plan)) {
        const Attachments::Connector line = Attachments::asConnector(one.item);
        if (!one.moves || bool(line) != lines)
          continue;
        const Snapshot before = Snapshot::take(one.item, *store);
        const QRectF frame = frameOf(one.item);
        if (line) {
          const Attachments::Ends ends =
              Attachments::endsOf(one.item, objects());
          QLineF to = Attachments::sceneLine(line);
          QGraphicsItem *start = one.start ? one.start : ends.from;
          QGraphicsItem *end = one.end ? one.end : ends.to;
          if ((one.start || one.end) && start && end && start != end)
            to = between(start, end);
          else if (one.start)
            to.setP1(Attachments::borderPoint(Attachments::outline(one.start),
                                              to.p2()));
          else if (one.end)
            to.setP2(Attachments::borderPoint(Attachments::outline(one.end),
                                              to.p1()));
          else
            to.translate(one.from["x"].toDouble(frame.x()) - frame.x(),
                         one.from["y"].toDouble(frame.y()) - frame.y());
          Attachments::setSceneLine(line, to);
          recordChange(before);
          continue;
        }
        const qreal width = one.from["width"].toDouble(frame.width()),
                    height = one.from["height"].toDouble(frame.height());
        if (auto *text = dynamic_cast<LatexTextItem *>(one.item)) {
          if (one.from.contains("width"))
            text->setWrapWidth(width);
        } else if (one.from.contains("width") || one.from.contains("height")) {
          const bool upright =
              one.item->sceneTransform().type() <= QTransform::TxTranslate;
          auto *rect = dynamic_cast<QGraphicsRectItem *>(one.item);
          auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(one.item);
          auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(one.item);
          const qreal sx = width / qMax(1.0, frame.width()),
                      sy = height / qMax(1.0, frame.height());
          if (upright && rect)
            rect->setRect(
                QRectF(rect->rect().topLeft(), QSizeF(width, height)));
          else if (upright && ellipse)
            ellipse->setRect(
                QRectF(ellipse->rect().topLeft(), QSizeF(width, height)));
          else if (upright && polygon)
            polygon->setPolygon(
                QTransform::fromScale(sx, sy).map(polygon->polygon()));
          else
            one.item->setTransform(one.item->transform() *
                                   QTransform::fromScale(sx, sy));
        }
        const QRectF now = frameOf(one.item);
        one.item->setPos(one.item->pos() +
                         QPointF(one.from["x"].toDouble(frame.x()),
                                 one.from["y"].toDouble(frame.y())) -
                         now.topLeft());
        recordChange(before);
      }
      if (!lines) {
        follow.update();
        if (std::unique_ptr<Action> followed = follow.takeAction())
          canvas_->addAction(std::move(followed));
      }
    }
  }

  // Then looks and words.
  for (const Planned &one : std::as_const(plan)) {
    auto *text = dynamic_cast<LatexTextItem *>(one.item);
    const Attachments::Connector line = Attachments::asConnector(one.item);
    if (one.look.touchesLines() || (text && one.look.touchesText())) {
      const Snapshot before = Snapshot::take(one.item, *store);
      applyLook(one.item, one.look);
      recordChange(before);
    }
    if (text && one.from.contains("text")) {
      const QString words = one.from["text"].toString();
      const Snapshot before = Snapshot::take(text, *store);
      const QPointF corner = frameOf(text).topLeft();
      rewrite(text, words);
      text->setPos(text->pos() + corner - frameOf(text).topLeft());
      recordChange(before);
    }
    if (!symbolName(one.item).isNull()) {
      if (one.from.contains("label"))
        canvas_->renameElement(one.item, one.from["label"].toString());
      continue;
    }
    if (text || !(line || Attachments::isShape(one.item)))
      continue;
    // The label, which a line keeps beside its middle.
    QGraphicsItem *noted =
        one.label.isValid() ? store->item(one.label) : nullptr;
    auto *label = dynamic_cast<LatexTextItem *>(
        noted ? noted : Attachments::labelFor(one.item, objects()));
    if (one.from.contains("label")) {
      const QString words = one.from["label"].toString();
      if (words.trimmed().isEmpty()) {
        if (label)
          canvas_->deleteItems({label});
        continue;
      }
      if (!label) {
        addLabel(one.item, words, one.look);
        continue;
      }
      const Snapshot before = Snapshot::take(label, *store);
      rewrite(label, words);
      applyLook(label, one.look);
      placeLabel(label, one.item);
      recordChange(before);
    } else if (label && (one.look.touchesText() || (line && one.moves))) {
      const Snapshot before = Snapshot::take(label, *store);
      applyLook(label, one.look);
      placeLabel(label, one.item);
      recordChange(before);
    }
  }
  emit canvas_->canvasModified();
  QJsonArray now;
  const QList<QGraphicsItem *> after = objects();
  for (const Planned &one : std::as_const(plan))
    now.append(
        summary(one.item, after, Attachments::labelFor(one.item, after)));
  QJsonObject reply{{"changed", now}};
  if (!notes.isEmpty())
    reply["notes"] = QJsonArray::fromStringList(notes);
  QList<QGraphicsItem *> changed;
  for (const Planned &one : std::as_const(plan))
    changed.append(one.item);
  addProblems(reply, changed);
  return ToolResult::json(reply);
}

ToolResult DrawingTools::remove(const QJsonObject &args) {
  QString error;
  const QList<QGraphicsItem *> doomed =
      find(args["ids"].toArray(), true, &error);
  if (!error.isEmpty())
    return ToolResult::error(error + QStringLiteral(" Nothing was deleted."));
  // Arrows that pointed at what goes are worth knowing about.
  const QList<QGraphicsItem *> all = objects();
  QJsonArray loose;
  for (QGraphicsItem *item : all) {
    if (doomed.contains(item) || !Attachments::asConnector(item))
      continue;
    const Attachments::Ends ends = Attachments::endsOf(item, all);
    if (doomed.contains(ends.from) || doomed.contains(ends.to))
      loose.append(idOf(item));
  }
  const int count = int(doomed.size());
  canvas_->deleteItems(doomed);
  emit canvas_->canvasModified();
  QJsonObject about{{"deleted", count}};
  if (!loose.isEmpty())
    about["lines_left_with_a_loose_end"] = loose;
  return ToolResult::json(about);
}

ToolResult DrawingTools::arrange(const QJsonObject &args) {
  const QString action = args["action"].toString();
  QString error;
  const QList<QGraphicsItem *> items =
      find(args["ids"].toArray(), true, &error);
  if (!error.isEmpty())
    return ToolResult::error(error);
  if (action == QLatin1String("tidy")) {
    std::optional<DiagramLayout::Direction> direction;
    if (args.contains("direction"))
      direction = directionFrom(args["direction"].toString());
    bool done = false;
    withSelection(items, [&]() { done = canvas_->tidyDiagram(direction); });
    if (!done)
      return ToolResult::error(*said_ + QLatin1Char('.'));
    return ToolResult::json(
        {{"done", true}, {"bounds", toJson(Canvas::visibleBounds(objects()))}});
  }
  static const QHash<QString, AlignmentMode> alignments = {
      {QStringLiteral("align_left"), AlignmentMode::Left},
      {QStringLiteral("align_center"), AlignmentMode::Center},
      {QStringLiteral("align_right"), AlignmentMode::Right},
      {QStringLiteral("align_top"), AlignmentMode::Top},
      {QStringLiteral("align_middle"), AlignmentMode::Middle},
      {QStringLiteral("align_bottom"), AlignmentMode::Bottom},
      {QStringLiteral("distribute_across"), AlignmentMode::DistributeAcross},
      {QStringLiteral("distribute_down"), AlignmentMode::DistributeDown}};
  const bool aligns = alignments.contains(action);
  const int least = action.startsWith(QLatin1String("distribute")) ? 3
                    : aligns || action == QLatin1String("group")   ? 2
                                                                   : 1;
  if (items.size() < least)
    return ToolResult::error(
        QStringLiteral("%1 needs at least %2 ids.").arg(action).arg(least));

  QJsonObject about{{"done", true}};
  withSelection(items, [&]() {
    if (aligns)
      canvas_->alignSelection(alignments.value(action));
    else if (action == QLatin1String("bring_to_front"))
      canvas_->bringToFront();
    else if (action == QLatin1String("send_to_back"))
      canvas_->sendToBack();
    else if (action == QLatin1String("group"))
      canvas_->groupSelectedItems();
    else if (action == QLatin1String("ungroup"))
      canvas_->ungroupSelectedItems();
    if (action.endsWith(QLatin1String("group"))) {
      QJsonArray now;
      for (QGraphicsItem *item : canvas_->scene_->selectedItems())
        now.append(idOf(item));
      about["ids"] = now;
    }
  });
  emit canvas_->canvasModified();
  return ToolResult::json(about);
}

ToolResult DrawingTools::editArea(const QJsonObject &args) {
  const QRectF region = toRect(args["region"].toObject());
  const QString effect = args["effect"].toString();
  QPainterPath path;
  path.addRect(region);
  const QPainterPath usersArea = canvas_->area();
  canvas_->setArea(path);
  canvas_->runAreaCommand(
      effect == QLatin1String("crop")   ? RegionBar::Command::Crop
      : effect == QLatin1String("blur") ? RegionBar::Command::Blur
                                        : RegionBar::Command::Pixelate);
  canvas_->clearArea();
  if (effect != QLatin1String("crop") && !usersArea.isEmpty())
    canvas_->setArea(usersArea);
  if (canvas_->actionGroup_ && canvas_->actionGroup_->isEmpty())
    return ToolResult::error(
        effect == QLatin1String("crop")
            ? QStringLiteral("The region is outside the page.")
            : QStringLiteral("There is nothing in that region to hide."));
  QJsonObject about{{"done", true}};
  if (canvas_->hasPage())
    about["page"] = toJson(canvas_->scene_->sceneRect());
  if (!said_->isEmpty())
    about["note"] = *said_;
  return ToolResult::json(about);
}

ToolResult DrawingTools::undo(int steps) {
  int done = 0;
  while (done < steps) {
    const Action *next = history_->nextUndo();
    if (!next || !next->isByAssistant())
      break;
    undo_();
    ++done;
  }
  if (done == 0)
    return ToolResult::error(
        history_->canUndo()
            ? QStringLiteral("The last change was made by the user, who can "
                             "undo it with Ctrl+Z.")
            : QStringLiteral("There is nothing to undo."));
  return ToolResult::json({{"undone", done}});
}

ToolResult DrawingTools::redo(int steps) {
  int done = 0;
  while (done < steps) {
    const Action *next = history_->nextRedo();
    if (!next || !next->isByAssistant())
      break;
    redo_();
    ++done;
  }
  if (done == 0)
    return ToolResult::error(QStringLiteral("There is nothing to redo."));
  return ToolResult::json({{"redone", done}});
}
