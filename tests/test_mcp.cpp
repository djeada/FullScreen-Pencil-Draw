/**
 * @file test_mcp.cpp
 * @brief Drawing with AI assistants: the protocol, the tools on a drawing,
 *        and the link to the app's window.
 */
#include "../src/core/animation_exporter.h"
#include "../src/core/app_constants.h"
#include "../src/core/item_store.h"
#include "../src/core/layer.h"
#include "../src/core/undo_redo_manager.h"
#include "../src/mcp/assistant_host.h"
#include "../src/mcp/drawing_tools.h"
#include "../src/mcp/json_schema.h"
#include "../src/mcp/mcp_server.h"
#include "../src/mcp/window_link.h"
#include "../src/widgets/attachments.h"
#include "../src/widgets/canvas.h"
#include "../src/widgets/latex_text_item.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFontInfo>
#include <QGraphicsRectItem>
#include <QJsonDocument>
#include <QPainter>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QUuid>
#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

namespace {

QJsonObject parse(const char *json) {
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(json, &error);
  if (error.error != QJsonParseError::NoError)
    qFatal("Bad JSON in the test: %s\n%s", qPrintable(error.errorString()),
           json);
  return document.object();
}

QString textOf(const ToolResult &result) {
  QString text;
  for (const QJsonValue &block : result.content)
    text += block.toObject()["text"].toString();
  return text;
}

QImage pictureOf(const ToolResult &result) {
  for (const QJsonValue &block : result.content)
    if (block.toObject()["type"] == "image")
      return QImage::fromData(QByteArray::fromBase64(
          block.toObject()["data"].toString().toLatin1()));
  return {};
}

QRectF rectOf(const QJsonValue &value) {
  const QJsonObject o = value.toObject();
  return QRectF(o["x"].toDouble(), o["y"].toDouble(), o["width"].toDouble(),
                o["height"].toDouble());
}

/// The way a client calls tools: checked against the schema first.
class Client {
public:
  Client() : host_(QStringLiteral("fspd-test-nobody-listens-here")) {
    for (const QJsonValue &tool : DrawingTools::catalogue())
      schemas_[tool.toObject()["name"].toString()] =
          tool.toObject()["inputSchema"].toObject();
    drawing = call("new_drawing", "{}").data["drawing"].toString();
  }
  ToolResult call(const QString &tool, QJsonObject args) {
    if (schemas_[tool]["properties"].toObject().contains("drawing") &&
        !args.contains("drawing"))
      args["drawing"] = drawing;
    const QString wrong = JsonSchema::problem(args, schemas_[tool]);
    return wrong.isEmpty() ? host_.call(tool, args) : ToolResult::error(wrong);
  }
  ToolResult call(const QString &tool, const char *json) {
    return call(tool, parse(json));
  }
  /// What describe_drawing says about each object, by label or text.
  QHash<QString, QJsonObject> described() {
    QHash<QString, QJsonObject> found;
    for (const QJsonValue &value :
         call("describe_drawing", "{}").data["objects"].toArray()) {
      const QJsonObject object = value.toObject();
      found[object.contains("label")  ? object["label"].toString()
            : object.contains("text") ? object["text"].toString()
                                      : object["type"].toString()] = object;
    }
    return found;
  }
  QString drawing;

private:
  AssistantHost host_;
  QHash<QString, QJsonObject> schemas_;
};

McpServer makeServer(QStringList *calls = nullptr) {
  return McpServer(DrawingTools::catalogue(), DrawingTools::instructions(),
                   [calls](const QString &tool, const QJsonObject &) {
                     if (calls)
                       calls->append(tool);
                     return ToolResult::json({{"ran", tool}});
                   });
}

QJsonObject ask(McpServer &server, const char *json) {
  return QJsonDocument::fromJson(server.handle(json)).object();
}

/// A modern request; @p extra is put into its params.
// (moc takes raw strings for plain ones: in this file they need an even
// number of quotes, and no #.)
QByteArray modern(const char *method, const char *extra = "") {
  return QByteArray(R"({"jsonrpc":"2.0","id":7,"method":"METHOD","params":{
      "_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28",
               "io.modelcontextprotocol/clientCapabilities":{}}EXTRA}})")
      .replace("METHOD", method)
      .replace("EXTRA", extra);
}

} // namespace

class TestMcp : public QObject {
  Q_OBJECT

private slots:
  // ------------------------------------------------------------- protocol
  void modernRequestsNeedNoHandshake() {
    McpServer server = makeServer();
    QJsonObject reply = ask(server, modern("server/discover"));
    QCOMPARE(reply["id"].toInt(), 7);
    QJsonObject result = reply["result"].toObject();
    QCOMPARE(result["resultType"].toString(), QString("complete"));
    QVERIFY(result["supportedVersions"].toArray().contains("2026-07-28"));
    QVERIFY(result["capabilities"].toObject().contains("tools"));
    QVERIFY(result["instructions"].toString().contains("draw_diagram"));
    QVERIFY(result["ttlMs"].toInt() > 0);
    QVERIFY(result["_meta"]
                .toObject()["io.modelcontextprotocol/serverInfo"]
                .toObject()
                .contains("name"));

    result = ask(server, modern("tools/list"))["result"].toObject();
    QCOMPARE(result["resultType"].toString(), QString("complete"));
    QCOMPARE(result["tools"].toArray().size(), 17);
    QCOMPARE(server.handle(modern("tools/list")),
             server.handle(modern("tools/list")));

    result =
        ask(server, modern("tools/call", R"(,"name":"list_symbols")"))["result"]
            .toObject();
    QCOMPARE(result["structuredContent"].toObject()["ran"].toString(),
             QString("list_symbols"));
    QCOMPARE(result["isError"].toBool(true), false);
    QVERIFY(!result["content"].toArray().isEmpty());
  }

  void olderClientsShakeHands() {
    McpServer server = makeServer();
    // Nothing before the handshake, except a ping
    QCOMPARE(ask(server,
                 R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})")["error"]
                 .toObject()["code"]
                 .toInt(),
             -32602);
    QVERIFY(ask(server, R"({"jsonrpc":"2.0","id":1,"method":"ping"})")
                .contains("result"));

    QJsonObject result =
        ask(server, R"({"jsonrpc":"2.0","id":"a","method":"initialize",
            "params":{"protocolVersion":"2025-06-18","capabilities":{},
            "clientInfo":{"name":"t","version":"1"}}})")["result"]
            .toObject();
    QCOMPARE(result["protocolVersion"].toString(), QString("2025-06-18"));
    QVERIFY(result.contains("serverInfo"));
    QVERIFY(!result.contains("resultType"));
    QVERIFY(server
                .handle(R"({"jsonrpc":"2.0",
        "method":"notifications/initialized"})")
                .isEmpty());
    result = ask(server,
                 R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})")["result"]
                 .toObject();
    QCOMPARE(result["tools"].toArray().size(), 17);
    QVERIFY(!result.contains("ttlMs"));

    // An unknown old version is answered with the newest one that is known.
    McpServer other = makeServer();
    result = ask(other, R"({"jsonrpc":"2.0","id":1,"method":"initialize",
        "params":{"protocolVersion":"1999-01-01"}})")["result"]
                 .toObject();
    QCOMPARE(result["protocolVersion"].toString(), QString("2025-11-25"));
  }

  void badMessagesGetTheRightErrors() {
    McpServer server = makeServer();
    const auto code = [&server](const QByteArray &line) {
      return QJsonDocument::fromJson(server.handle(line))
          .object()["error"]
          .toObject()["code"]
          .toInt();
    };
    QCOMPARE(code("{nonsense"), -32700);
    QCOMPARE(code(R"({"id":1,"method":"ping"})"), -32600);
    QCOMPARE(code(R"({"jsonrpc":"2.0","id":null,"method":"ping"})"), -32600);
    QCOMPARE(code(modern("no/such")), -32601);
    QCOMPARE(code(modern("tools/call", R"(,"name":"no_such_tool")")), -32602);
    QCOMPARE(code(modern("tools/call", R"(,"name":"undo","arguments":[1])")),
             -32602);
    // No version of the protocol, and one nobody knows
    QCOMPARE(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})"), -32602);
    const QJsonObject error =
        ask(server, R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":
            {"_meta":{"io.modelcontextprotocol/protocolVersion":"2099-01-01",
            "io.modelcontextprotocol/clientCapabilities":{}}}})")["error"]
            .toObject();
    QCOMPARE(error["code"].toInt(), -32022);
    QCOMPARE(error["data"].toObject()["requested"].toString(),
             QString("2099-01-01"));
    QVERIFY(
        error["data"].toObject()["supported"].toArray().contains("2026-07-28"));
    // No reply to blank lines, notifications or answers
    QVERIFY(server.handle("\n").isEmpty());
    QVERIFY(server
                .handle(R"({"jsonrpc":"2.0","method":
        "notifications/cancelled","params":{"requestId":7}})")
                .isEmpty());
    QVERIFY(server.handle(R"({"jsonrpc":"2.0","id":3,"result":{}})").isEmpty());
  }

  void wrongArgumentsNeverReachTheTool() {
    QStringList calls;
    McpServer server = makeServer(&calls);
    const auto problem = [&server](const char *arguments) {
      const QJsonObject result =
          ask(server,
              modern("tools/call",
                     (QByteArray(R"(,"name":"draw","arguments":)") + arguments)
                         .constData()))["result"]
              .toObject();
      return result["isError"].toBool() ? result["content"]
                                              .toArray()
                                              .first()
                                              .toObject()["text"]
                                              .toString()
                                        : QString();
    };
    QVERIFY(problem(R"({"objects":[]})").contains("\"drawing\" is missing"));
    QVERIFY(problem(R"({"drawing":"d1","objects":[]})").contains("at least 1"));
    QVERIFY(problem(R"({"drawing":"d1","objects":[{"type":"blob"}]})")
                .contains("objects[0].type"));
    QVERIFY(
        problem(
            R"({"drawing":"d1","objects":[{"type":"text","colour":"red"}]})")
            .contains("text_color"));
    QVERIFY(problem(R"({"drawing":"d1","objects":[{"type":"text","x":"5"}]})")
                .contains("must be of type number"));
    QVERIFY(calls.isEmpty());
    QVERIFY(
        problem(R"({"drawing":"d1","objects":[{"type":"text"}]})").isEmpty());
    QCOMPARE(calls, QStringList{"draw"});
  }

  void everyToolIsWellFormed() {
    const QJsonArray tools = DrawingTools::catalogue();
    QSet<QString> names;
    Client client;
    for (const QJsonValue &value : tools) {
      const QJsonObject tool = value.toObject();
      const QString name = tool["name"].toString();
      QVERIFY2(!names.contains(name), qPrintable(name));
      names.insert(name);
      QVERIFY(!tool["description"].toString().isEmpty());
      const QJsonObject schema = tool["inputSchema"].toObject();
      QCOMPARE(schema["type"].toString(), QString("object"));
      QVERIFY(!QJsonDocument(tool).toJson().contains("@use"));
      // Known to the program, not only to the catalogue
      const ToolResult result = client.call(name, QJsonObject());
      QVERIFY2(!textOf(result).contains("Unknown tool"), qPrintable(name));
    }
  }

  // ---------------------------------------------------------------- tools
  void drawsWhatItIsTold() {
    Client client;
    const ToolResult result = client.call("draw", R"({"objects":[
      {"type":"rectangle","key":"a","x":100,"y":100,"width":160,"height":80,
       "fill":"moccasin","stroke":"tomato","stroke_width":3,"rounded":true,
       "label":"Start"},
      {"type":"ellipse","key":"b","x":400,"y":100,"width":160,"height":80,
       "stroke_style":"dashed","label":"Stop"},
      {"type":"arrow","from":"a","to":"b","label":"go"},
      {"type":"diamond","x":100,"y":300,"width":100,"height":100},
      {"type":"polygon","points":[[300,300],[400,300],[350,380]],"fill":"red"},
      {"type":"line","points":[[0,500],[200,500]]},
      {"type":"line","points":[[0,520],[100,560],[200,520]]},
      {"type":"curve","points":[[300,500],[350,450],[400,520]]},
      {"type":"text","x":50,"y":600,"text":"Hello","font_size":20},
      {"type":"symbol","symbol":"database","x":600,"y":300,"label":"Orders"}
    ]})");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QCOMPARE(result.data["drawn"].toArray().size(), 10);

    const auto objects = client.described();
    const QJsonObject start = objects["Start"], stop = objects["Stop"];
    QCOMPARE(start["type"].toString(), QString("rectangle"));
    QCOMPARE(rectOf(start), QRectF(100, 100, 160, 80));
    QCOMPARE(start["fill"].toString(), QString("#ffe4b5"));
    QCOMPARE(start["stroke"].toString(), QString("#ff6347"));
    QCOMPARE(start["rounded"].toBool(), true);
    QCOMPARE(stop["type"].toString(), QString("ellipse"));
    const QJsonObject arrow = objects["go"];
    QCOMPARE(arrow["type"].toString(), QString("arrow"));
    QCOMPARE(arrow["from"], start["id"]);
    QCOMPARE(arrow["to"], stop["id"]);
    // From edge to edge
    const QJsonArray ends = arrow["points"].toArray();
    QCOMPARE(ends.at(0).toArray().at(0).toDouble(), 260.0);
    QCOMPARE(ends.at(1).toArray().at(0).toDouble(), 400.0);
    QCOMPARE(objects["Hello"]["font_size"].toInt(), 20);
    QCOMPARE(rectOf(objects["Hello"]).topLeft(), QPointF(50, 600));
    QCOMPARE(objects["Orders"]["symbol"].toString(), QString("database"));
    QCOMPARE(rectOf(objects["Orders"]).topLeft(), QPointF(600, 300));

    // All of it is one step.
    QCOMPARE(client.call("undo", "{}").data["undone"].toInt(), 1);
    QVERIFY(client.described().isEmpty());
    QVERIFY(client.call("undo", "{}").isError);
    QCOMPARE(client.call("redo", "{}").data["redone"].toInt(), 1);
    QCOMPARE(client.described().size(), int(objects.size()));
  }

  void describedInPages() {
    Client client;
    const ToolResult drawn = client.call("draw", R"({"objects":[
      {"type":"rectangle","x":0,"y":0,"width":80,"height":60},
      {"type":"rectangle","x":200,"y":0,"width":80,"height":60},
      {"type":"rectangle","x":400,"y":0,"width":80,"height":60}
    ]})");
    QVERIFY2(!drawn.isError, qPrintable(textOf(drawn)));
    const auto idsOf = [](const ToolResult &page) {
      QStringList ids;
      for (const QJsonValue &object : page.data["objects"].toArray())
        ids << object.toObject()["id"].toString();
      return ids;
    };

    const ToolResult whole = client.call("describe_drawing", "{}");
    QCOMPARE(idsOf(whole).size(), 3);
    QVERIFY(!whole.data.contains("more_from_offset"));

    const ToolResult first = client.call("describe_drawing", {{"limit", 2}});
    QCOMPARE(idsOf(first).size(), 2);
    QCOMPARE(first.data["total"].toInt(), 3);
    QCOMPARE(first.data["more_from_offset"].toInt(), 2);

    const ToolResult last = client.call(
        "describe_drawing",
        {{"limit", 2}, {"offset", first.data["more_from_offset"]}});
    QCOMPARE(idsOf(last).size(), 1);
    QCOMPARE(last.data["total"].toInt(), 3);
    QVERIFY(!last.data.contains("more_from_offset"));

    QCOMPARE(idsOf(first) + idsOf(last), idsOf(whole));
  }

  void mistakesDrawNothing_data() {
    QTest::addColumn<QByteArray>("object");
    QTest::addColumn<QString>("says");
    QTest::newRow("no size")
        << QByteArray(R"({"type":"rectangle","x":1,"y":1})") << "width, height";
    QTest::newRow("no such shape")
        << QByteArray(R"({"type":"arrow","from":"a","to":"nowhere"})")
        << "nowhere";
    QTest::newRow("to itself")
        << QByteArray(R"({"type":"arrow","from":"a","to":"a"})") << "itself";
    QTest::newRow("colour")
        << QByteArray(R"json({"type":"rectangle","x":1,"y":1,"width":9,
                              "height":9,"fill":"rgb(1,2,3)"})json")
        << "not a colour";
    QTest::newRow("symbol")
        << QByteArray(R"({"type":"symbol","x":1,"y":1,"symbol":"unicorn"})")
        << "list_symbols";
    QTest::newRow("picture")
        << QByteArray(R"({"type":"image","x":1,"y":1,"path":"/no/such.png"})")
        << "/no/such.png";
    QTest::newRow("same key")
        << QByteArray(R"({"type":"ellipse","key":"a","x":1,"y":1,"width":9,
                          "height":9})")
        << "twice";
    QTest::newRow("empty text")
        << QByteArray(R"({"type":"text","x":1,"y":1,"text":" "})") << "empty";
  }
  void mistakesDrawNothing() {
    QFETCH(QByteArray, object);
    QFETCH(QString, says);
    Client client;
    const ToolResult result = client.call(
        "draw", (R"({"objects":[{"type":"rectangle","key":"a","x":0,"y":0,
                 "width":50,"height":50},)" +
                 object + "]}")
                    .constData());
    QVERIFY(result.isError);
    QVERIFY2(textOf(result).contains(says), qPrintable(textOf(result)));
    QVERIFY(textOf(result).startsWith("objects[1]"));
    QCOMPARE(client.described().size(), 0);
  }

  void diagramsAreLaidOut() {
    Client client;
    const ToolResult result = client.call("draw_diagram", R"({
      "nodes":[{"key":"req","label":"Request"},
               {"key":"ok","label":"Signed in?","shape":"diamond"},
               {"key":"login","label":"Show the sign-in page"},
               {"key":"page","label":"Render page","fill":"honeydew"},
               {"key":"db","shape":"symbol","symbol":"database"}],
      "edges":[{"from":"req","to":"ok"},{"from":"ok","to":"login","label":"no"},
               {"from":"ok","to":"page","label":"yes"},
               {"from":"login","to":"req","stroke_style":"dashed"},
               {"from":"page","to":"db"},{"from":"db","to":"page"}]})");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QVERIFY2(!result.data.contains("problems"), qPrintable(textOf(result)));
    const QJsonArray nodes = result.data["nodes"].toArray();
    QCOMPARE(nodes.size(), 5);
    QCOMPARE(result.data["edges"].toArray().size(), 6);
    QVERIFY(rectOf(nodes[0]).bottom() < rectOf(nodes[1]).top());
    QVERIFY(rectOf(nodes[1]).bottom() < rectOf(nodes[3]).top());
    for (int i = 0; i < nodes.size(); ++i)
      for (int j = i + 1; j < nodes.size(); ++j)
        QVERIFY(!rectOf(nodes[i]).intersects(rectOf(nodes[j])));
    // Every arrow is attached, also the two between the same boxes.
    int attached = 0;
    for (const QJsonValue &object :
         client.call("describe_drawing", "{}").data["objects"].toArray())
      attached += object.toObject().contains("from") &&
                  object.toObject().contains("to");
    QCOMPARE(attached, 6);

    // A second one goes beside the first.
    const QRectF first = rectOf(result.data["bounds"]);
    const ToolResult second =
        client.call("draw_diagram", R"({"nodes":[{"key":"x"}]})");
    QVERIFY(rectOf(second.data["bounds"]).left() > first.right());

    QVERIFY(client
                .call("draw_diagram", R"({"nodes":[{"key":"a"}],
        "edges":[{"from":"a","to":"b"}]})")
                .isError);
  }

  void wordsOnArrowsCoverNothing() {
    Canvas canvas;
    UndoRedoManager history;
    canvas.setUndoRedoManager(&history);
    DrawingTools tools(&canvas, &history);
    const ToolResult made =
        tools.call("draw_diagram", parse(R"({"direction":"right",
      "nodes":[{"key":"gw","label":"API gateway"},{"key":"auth"},
               {"key":"orders"},{"key":"q","label":"In stock?",
               "shape":"diamond"},{"key":"db","shape":"symbol",
               "symbol":"database"},{"key":"mail"},{"key":"back"}],
      "edges":[{"from":"gw","to":"auth","label":"verify the token"},
               {"from":"gw","to":"orders","label":"POST /orders"},
               {"from":"orders","to":"q","label":"look up"},
               {"from":"orders","to":"db","label":"write"},
               {"from":"q","to":"mail","label":"yes"},
               {"from":"q","to":"back","label":"no"},
               {"from":"back","to":"orders","label":"try again later"}]})"));
    QVERIFY(!made.isError);
    QVERIFY2(!made.data.contains("problems"), qPrintable(textOf(made)));
    QList<QRectF> taken;
    QList<QGraphicsItem *> words;
    const QList<QGraphicsItem *> all = canvas.scene()->items();
    for (QGraphicsItem *item : all) {
      if (item->parentItem() ||
          !item->flags().testFlag(QGraphicsItem::ItemIsSelectable))
        continue; // helpers of the canvas
      if (item->data(AppConstants::LineLabelDataKey).toBool())
        words.append(item);
      else if (Attachments::isShape(item))
        taken.append(Attachments::outline(item).boundingRect());
    }
    QCOMPARE(taken.size(), 7);
    QCOMPARE(words.size(), 7);
    for (const QGraphicsItem *text : std::as_const(words)) {
      const QRectF at = Attachments::wordsRect(text).adjusted(3, 3, -3, -3);
      for (const QRectF &other : std::as_const(taken))
        QVERIFY(!at.intersects(other));
      taken.append(at);
    }
    // Each of them is still known as the words of its own arrow.
    QSet<QString> labels;
    for (const QJsonValue &object :
         tools.call("describe_drawing", {}).data["objects"].toArray())
      if (object.toObject()["type"] == "arrow")
        labels.insert(object.toObject()["label"].toString());
    QCOMPARE(labels.size(), 7);
    history.clear();
  }

  void labelsFitTheirShapes() {
    Client client;
    const QString words = "Check whether the customer has paid the invoice";
    for (const char *shape : {"rectangle", "ellipse", "diamond"}) {
      const ToolResult result = client.call(
          "draw_diagram",
          QJsonObject{{"nodes", QJsonArray{QJsonObject{{"key", "k"},
                                                       {"label", words},
                                                       {"shape", shape}}}}});
      QVERIFY(!result.isError);
    }
    // Compare the picture with and without the words: nothing sticks out.
    for (const QJsonValue &value :
         client.call("describe_drawing", "{}").data["objects"].toArray()) {
      const QJsonObject object = value.toObject();
      QCOMPARE(object["label"].toString(), words);
      const QRectF frame = rectOf(object).adjusted(-30, -30, 30, 30);
      const QJsonObject region{{"x", frame.x()},
                               {"y", frame.y()},
                               {"width", frame.width()},
                               {"height", frame.height()}};
      const QImage with =
          pictureOf(client.call("view_drawing", {{"region", region}}));
      client.call("edit_objects",
                  {{"changes", QJsonArray{QJsonObject{{"id", object["id"]},
                                                      {"label", ""}}}}});
      const QImage without =
          pictureOf(client.call("view_drawing", {{"region", region}}));
      client.call("undo", "{}");
      QCOMPARE(with.size(), without.size());
      // The outline is still whole where the words are drawn.
      int covered = 0, inkOutside = 0;
      for (int y = 0; y < with.height(); ++y)
        for (int x = 0; x < with.width(); ++x) {
          if (with.pixel(x, y) == without.pixel(x, y))
            continue;
          covered += qGray(without.pixel(x, y)) < 100;
          inkOutside += x < 50 || y < 50 || x > with.width() - 50 ||
                        y > with.height() - 50;
        }
      QCOMPARE(covered, 0);
      QCOMPARE(inkOutside, 0);
    }
  }

  void shapesMakeRoomForTheirLabels() {
    Client client;
    const ToolResult drawn = client.call("draw", R"({"objects":[
      {"type":"rectangle","key":"r","x":0,"y":0,"width":400,"height":70,
       "label":"169 shader files of its own","font_size":36},
      {"type":"ellipse","x":500,"y":0,"width":120,"height":60,
       "label":"Check whether the customer has paid the invoice"},
      {"type":"diamond","x":800,"y":0,"width":100,"height":60,
       "label":"Is the invoice paid already?"},
      {"type":"rectangle","x":0,"y":400,"width":60,"height":60,
       "label":"Internationalisation"}]})");
    QVERIFY(!drawn.isError);
    QCOMPARE(drawn.data["notes"].toArray().size(), 4);
    QVERIFY2(!drawn.data.contains("problems"),
             qPrintable(QString::fromUtf8(
                 QJsonDocument(drawn.data["problems"].toArray()).toJson())));
    const QJsonArray made = drawn.data["drawn"].toArray();
    QVERIFY(rectOf(made[0].toObject()).height() > 70);
    QCOMPARE(rectOf(made[0].toObject()).width(), 400.0);
    QCOMPARE(rectOf(made[0].toObject()).center(), QPointF(200, 35));
    QVERIFY(rectOf(made[3].toObject()).width() > 60);

    // A longer label, or a smaller size, cannot leave words outside either.
    const QJsonValue id = made[0].toObject()["id"];
    const ToolResult shrunk = client.call(
        "edit_objects",
        {{"changes", QJsonArray{QJsonObject{
                         {"id", id}, {"width", 120}, {"height", 40}}}}});
    QVERIFY(!shrunk.isError);
    QCOMPARE(shrunk.data["notes"].toArray().size(), 1);
    QVERIFY(!shrunk.data.contains("problems"));
    QVERIFY(rectOf(shrunk.data["changed"].toArray()[0].toObject()).height() >
            40);

    // A label that fits changes nothing.
    const ToolResult fine = client.call("draw", R"({"objects":[
      {"type":"rectangle","x":0,"y":700,"width":200,"height":80,
       "label":"Start"}]})");
    QVERIFY(!fine.data.contains("notes"));
    QCOMPARE(rectOf(fine.data["drawn"].toArray()[0].toObject()),
             QRectF(0, 700, 200, 80));
  }

  void untidyLayoutsAreReported() {
    Client client;
    const auto faults = [](const ToolResult &result) {
      QStringList list;
      for (const QJsonValue &value : result.data["problems"].toArray())
        list << value.toString();
      return list.join('\n');
    };
    const ToolResult tidy = client.call("draw", R"({"objects":[
      {"type":"rectangle","x":0,"y":0,"width":300,"height":200},
      {"type":"text","x":20,"y":20,"text":"Inside the box"},
      {"type":"ellipse","x":0,"y":300,"width":300,"height":120},
      {"type":"arrow","points":[[400,100],[600,100]],"label":"go"}]})");
    QCOMPARE(faults(tidy), QString());
    // Words are where they were asked for, not a margin further on.
    const QRectF words = rectOf(client.described()["Inside the box"]);
    QCOMPARE(words.topLeft(), QPointF(20, 20));

    const ToolResult onEdge = client.call("draw", R"({"objects":[
      {"type":"text","x":260,"y":80,"text":"across the border"}]})");
    QVERIFY2(faults(onEdge).contains("crosses the edge of rectangle"),
             qPrintable(faults(onEdge)));

    const ToolResult onWords = client.call("draw", R"({"objects":[
      {"type":"text","x":25,"y":22,"text":"on top of it"}]})");
    QVERIFY2(faults(onWords).contains("overlaps"), qPrintable(faults(onWords)));

    const ToolResult onText = client.call("draw", R"({"objects":[
      {"type":"line","points":[[10,36],[200,36]]}]})");
    QVERIFY2(faults(onText).contains("is crossed by line"),
             qPrintable(faults(onText)));

    // The whole drawing is looked at when it is described.
    const QString all = faults(client.call("describe_drawing", "{}"));
    QVERIFY(all.contains("crosses the edge"));
    QVERIFY(all.contains("overlaps"));
    QVERIFY(all.contains("is crossed by"));
  }

  void whatLeavesThePageIsReported() {
    Client client;
    client.drawing = client.call("new_drawing", R"({"width":400,"height":300})")
                         .data["drawing"]
                         .toString();
    const ToolResult inside = client.call("draw", R"({"objects":[
      {"type":"rectangle","x":20,"y":20,"width":100,"height":60}]})");
    QVERIFY(!inside.data.contains("problems"));
    const ToolResult outside = client.call("draw", R"({"objects":[
      {"type":"text","x":340,"y":100,"text":"runs off to the right"}]})");
    const QString said = outside.data["problems"].toArray()[0].toString();
    QVERIFY2(said.contains("reaches off the page"), qPrintable(said));
  }

  void editsKeepADiagramTogether() {
    Client client;
    client.call("draw", R"({"objects":[
      {"type":"rectangle","key":"a","x":0,"y":0,"width":100,"height":60,"label":"A"},
      {"type":"rectangle","key":"b","x":300,"y":0,"width":100,"height":60,"label":"B"},
      {"type":"rectangle","key":"c","x":300,"y":300,"width":100,"height":60,"label":"C"},
      {"type":"arrow","from":"a","to":"b","label":"link"}]})");
    auto objects = client.described();
    const QString a = objects["A"]["id"].toString(),
                  c = objects["C"]["id"].toString(),
                  link = objects["link"]["id"].toString();

    // Moving a box takes its label and its arrow along.
    ToolResult result =
        client.call("edit_objects",
                    {{"changes", QJsonArray{QJsonObject{{"id", a},
                                                        {"x", 0},
                                                        {"y", 200},
                                                        {"width", 200},
                                                        {"fill", "#000080"},
                                                        {"label", "First"}}}}});
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    objects = client.described();
    QCOMPARE(rectOf(objects["First"]), QRectF(0, 200, 200, 60));
    QCOMPARE(objects["First"]["fill"].toString(), QString("#000080"));
    QCOMPARE(objects["link"]["from"].toString(), a);
    QVERIFY(
        objects["link"]["points"].toArray().at(0).toArray().at(1).toDouble() >
        190);

    // The arrow is led elsewhere.
    result = client.call(
        "edit_objects",
        {{"changes", QJsonArray{QJsonObject{{"id", link}, {"to", c}}}}});
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    objects = client.described();
    QCOMPARE(objects["link"]["from"].toString(), a);
    QCOMPARE(objects["link"]["to"].toString(), c);

    // Both steps can be taken back, to exactly what was there.
    client.call("undo", R"({"steps":2})");
    objects = client.described();
    QCOMPARE(rectOf(objects["A"]), QRectF(0, 0, 100, 60));
    QVERIFY(!objects["A"].contains("fill"));
    QCOMPARE(
        objects["link"]["points"].toArray().at(0).toArray().at(0).toDouble(),
        100.0);
    client.call("redo", R"({"steps":2})");
    objects = client.described();
    QCOMPARE(objects["link"]["to"].toString(), c);
    QCOMPARE(rectOf(objects["First"]), QRectF(0, 200, 200, 60));

    // Unknown ids and impossible wishes change nothing.
    QVERIFY(client.call("edit_objects", R"({"changes":[{"id":"nope","x":1}]})")
                .isError);
    QVERIFY(client
                .call("edit_objects",
                      {{"changes",
                        QJsonArray{QJsonObject{{"id", a}, {"text", "x"}}}}})
                .isError);

    result = client.call("delete_objects", {{"ids", QJsonArray{a}}});
    QCOMPARE(result.data["lines_left_with_a_loose_end"].toArray(),
             QJsonArray{link});
    objects = client.described();
    QVERIFY(!objects.contains("First")); // nor does its label stay behind
  }

  void arrangesAndTidies() {
    Client client;
    client.call("draw", R"({"objects":[
      {"type":"rectangle","key":"a","x":37,"y":300,"width":100,"height":60,"label":"A"},
      {"type":"rectangle","key":"b","x":300,"y":11,"width":100,"height":60,"label":"B"},
      {"type":"rectangle","key":"c","x":520,"y":190,"width":100,"height":60,"label":"C"},
      {"type":"arrow","from":"a","to":"b"},{"type":"arrow","from":"a","to":"c"}]})");
    auto objects = client.described();
    const QJsonArray ids{objects["A"]["id"], objects["B"]["id"],
                         objects["C"]["id"]};
    QVERIFY(
        !client.call("arrange_objects", {{"action", "align_top"}, {"ids", ids}})
             .isError);
    objects = client.described();
    QCOMPARE(objects["A"]["y"].toDouble(), 11.0);
    QCOMPARE(objects["C"]["y"].toDouble(), 11.0);
    client.call("undo", "{}");

    const ToolResult result = client.call(
        "arrange_objects", R"({"action":"tidy","direction":"right"})");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    objects = client.described();
    QCOMPARE(objects["B"]["x"], objects["C"]["x"]);
    QVERIFY(objects["A"]["x"].toDouble() < objects["B"]["x"].toDouble() - 100);
    client.call("undo", "{}");
    objects = client.described();
    QCOMPARE(objects["A"]["x"].toDouble(), 37.0);

    const ToolResult grouped =
        client.call("arrange_objects", {{"action", "group"}, {"ids", ids}});
    QCOMPARE(grouped.data["ids"].toArray().size(), 1);
    QVERIFY(client
                .call("arrange_objects",
                      {{"action", "group"}, {"ids", QJsonArray{ids[0]}}})
                .isError);
  }

  void filesRoundTripAndAreNotOverwritten() {
    QTemporaryDir dir;
    Client client;
    client.call("draw", R"({"objects":[{"type":"rectangle","x":0,"y":0,
        "width":100,"height":60,"rounded":true,"label":"Kept"}]})");
    const QString project = dir.filePath("plan.fspd");
    QVERIFY(!client.call("save_drawing", {{"path", project}}).isError);
    // Its own file may be saved again, others' only on request.
    QVERIFY(!client.call("save_drawing", {{"path", project}}).isError);
    const QString picture = dir.filePath("photo.png");
    QImage photo(300, 200, QImage::Format_RGB32);
    photo.fill(Qt::green);
    QVERIFY(photo.save(picture));
    ToolResult result = client.call("save_drawing", {{"path", picture}});
    QVERIFY(result.isError);
    QVERIFY(textOf(result).contains("overwrite"));
    QCOMPARE(QImage(picture).pixelColor(5, 5), QColor(Qt::green));
    for (const char *name : {"a.png", "a.pdf", "a.jpg", "a.webp"})
      if (const ToolResult saved =
              client.call("save_drawing", {{"path", dir.filePath(name)}});
          saved.isError)
        QVERIFY2(textOf(saved).contains("format", Qt::CaseInsensitive) ||
                     textOf(saved).contains("WebP"),
                 qPrintable(textOf(saved)));
    QVERIFY(client.call("save_drawing", {{"path", "relative.png"}}).isError);
    const QString unknown = dir.filePath("a.xyz");
    result = client.call("save_drawing", {{"path", unknown}});
    QVERIFY(result.isError);
    const QString hint = textOf(result);
    for (const char *extension : {".jpg", ".jpeg", ".tif", ".tiff"})
      QVERIFY2(hint.contains(QString::fromLatin1(extension) + ','),
               qPrintable(hint));
    QVERIFY(!QFileInfo::exists(unknown));

    // The public tool description should advertise the same aliases.
    QString description;
    for (const QJsonValue &tool : DrawingTools::catalogue())
      if (tool.toObject()["name"] == "save_drawing")
        description = tool.toObject()["description"].toString();
    for (const char *extension : {".jpg", ".jpeg", ".tif", ".tiff"})
      QVERIFY2(description.contains(QString::fromLatin1(extension) + ','),
               qPrintable(description));
    QVERIFY(client
                .call("save_drawing",
                      {{"path", dir.filePath("no/such/folder.png")}})
                .isError);

    result = client.call("open_drawing", {{"path", project}});
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    client.drawing = result.data["drawing"].toString();
    QCOMPARE(client.described()["Kept"]["rounded"].toBool(), true);

    // A picture becomes a page that can be annotated.
    result = client.call("open_drawing", {{"path", picture}});
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QCOMPARE(result.data["width"].toInt(), 300);
    client.drawing = result.data["drawing"].toString();
    QVERIFY(!client
                 .call("draw", R"({"objects":[{"type":"rectangle","x":50,
        "y":50,"width":100,"height":60,"fill":"red","stroke":"none"}]})")
                 .isError);
    const QImage seen = pictureOf(client.call("view_drawing", "{}"));
    QCOMPARE(seen.size(), QSize(600, 400));
    QCOMPARE(seen.pixelColor(200, 160), QColor(Qt::red));
    QCOMPARE(seen.pixelColor(20, 20), QColor(Qt::green));
    QVERIFY(client.call("open_drawing", {{"path", dir.filePath("gone.png")}})
                .isError);
    QFile broken(dir.filePath("broken.fspd"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("not a project");
    broken.close();
    QVERIFY(client.call("open_drawing", {{"path", broken.fileName()}})
                .isError); // and no dialog is waiting for a click
  }

  void hidesAndCrops() {
    QTemporaryDir dir;
    QImage photo(300, 200, QImage::Format_RGB32);
    photo.fill(Qt::white);
    QPainter painter(&photo);
    for (int x = 100; x < 200; x += 4)
      painter.fillRect(x, 80, 2, 40, Qt::black);
    painter.end();
    const QString path = dir.filePath("shot.png");
    QVERIFY(photo.save(path));
    Client client;
    client.drawing = client.call("open_drawing", {{"path", path}})
                         .data["drawing"]
                         .toString();
    const char *region = R"({"effect":"pixelate","region":
        {"x":90,"y":70,"width":120,"height":60}})";
    QVERIFY(!client.call("edit_area", region).isError);
    QImage seen = pictureOf(client.call("view_drawing", "{}"));
    int black = 0;
    for (int x = 0; x < seen.width(); ++x)
      black += qGray(seen.pixel(x, seen.height() / 2)) < 40;
    QCOMPARE(black, 0);
    const ToolResult result = client.call("edit_area", R"({"effect":"crop",
        "region":{"x":100,"y":50,"width":150,"height":100}})");
    QCOMPARE(rectOf(result.data["page"]), QRectF(0, 0, 150, 100));
    client.call("undo", R"({"steps":2})");
    seen = pictureOf(client.call("view_drawing", "{}"));
    QCOMPARE(seen.size(), QSize(600, 400));
  }

  void handDrawnShapesStayWhatTheyAre() {
    Client client;
    const char *shapes = R"({"objects":[
      {"type":"rectangle","key":"a","x":100,"y":100,"width":160,"height":80,
       "fill":"tomato","fill_style":"hatched","sketch":true,"label":"Start"},
      {"type":"ellipse","key":"b","x":400,"y":100,"width":160,"height":80,
       "sketch":true,"label":"Stop"},
      {"type":"arrow","from":"a","to":"b","label":"go","sketch":true}]})";
    QVERIFY(!client.call("draw", shapes).isError);
    const auto drawn = client.described();
    QCOMPARE(rectOf(drawn["Start"]), QRectF(100, 100, 160, 80));
    QCOMPARE(drawn["Start"]["fill_style"].toString(), QString("hatched"));
    QCOMPARE(drawn["go"]["from"], drawn["Start"]["id"]);
    for (const char *name : {"Start", "Stop", "go"})
      QVERIFY2(drawn[name]["sketch"].toBool(), name);

    // The same strokes whenever it is looked at, and in the file.
    const auto look = [](Client &at) {
      return pictureOf(at.call("view_drawing", "{}"));
    };
    const QImage picture = look(client);
    QVERIFY(!picture.isNull());
    QCOMPARE(look(client), picture);
    QTemporaryDir dir;
    const QString project = dir.filePath("hand.fspd");
    QVERIFY(!client.call("save_drawing", {{"path", project}}).isError);
    Client other;
    other.drawing = other.call("open_drawing", {{"path", project}})
                        .data["drawing"]
                        .toString();
    QCOMPARE(look(other), picture);

    // With a ruler, and by hand again.
    const QJsonObject ruler{{"id", drawn["Stop"]["id"]}, {"sketch", false}};
    QVERIFY(
        !client.call("edit_objects", {{"changes", QJsonArray{ruler}}}).isError);
    QVERIFY(!client.described()["Stop"].contains("sketch"));
    QVERIFY(look(client) != picture);
    client.call("undo", "{}");
    QCOMPARE(look(client), picture);
  }

  void fontsMustBeInstalled() {
    Client client;
    const ToolResult result = client.call("draw", R"({"objects":[
        {"type":"text","x":0,"y":0,"text":"Hi","font":"No Such Font"}]})");
    QVERIFY(result.isError);
    QVERIFY(textOf(result).contains("No Such Font"));
    QVERIFY(client.described().isEmpty());

    const QString family = QFontInfo(QFont()).family();
    if (family.isEmpty() || family == "Arial")
      QSKIP("No other font to try");
    const QJsonObject text{
        {"type", "text"},           {"x", 0},      {"y", 0}, {"text", "Hi"},
        {"font", family.toUpper()}, {"bold", true}};
    const ToolResult drawn =
        client.call("draw", {{"objects", QJsonArray{text}}});
    QVERIFY2(!drawn.isError, qPrintable(textOf(drawn)));
    QCOMPARE(client.described()["Hi"]["font"].toString(), family);
    QCOMPARE(client.described()["Hi"]["bold"].toBool(), true);
  }

  void textIsAlignedToItsPlace() {
    Client client;
    QVERIFY(!client
                 .call("draw", R"({"objects":[
        {"type":"text","x":500,"y":0,"text":"Left","align":"left"},
        {"type":"text","x":500,"y":50,"text":"Middle","align":"center"},
        {"type":"text","x":500,"y":100,"text":"Right","align":"right"}]})")
                 .isError);
    const auto drawn = client.described();
    QCOMPARE(rectOf(drawn["Left"]).left(), 500.0);
    QVERIFY(qAbs(rectOf(drawn["Right"]).right() - 500) < 1);

    // The box of a text has an empty margin on its left. What has to be in
    // the middle is the letters.
    const ToolResult page = client.call(
        "new_drawing",
        {{"width", 1000}, {"height", 200}, {"background", "white"}});
    client.drawing = page.data["drawing"].toString();
    QVERIFY(!client
                 .call("draw", R"({"objects":[
        {"type":"text","x":500,"y":50,"text":"HHHHHH","align":"center",
         "font_size":40,"stroke":"black"}]})")
                 .isError);
    const QImage picture =
        pictureOf(client.call("view_drawing", {{"max_size", 1000}}));
    QCOMPARE(picture.size(), QSize(1000, 200));
    int left = picture.width(), right = -1;
    for (int y = 0; y < picture.height(); ++y)
      for (int x = 0; x < picture.width(); ++x)
        if (qGray(picture.pixel(x, y)) < 128) {
          left = qMin(left, x);
          right = qMax(right, x);
        }
    QVERIFY(right > left);
    QVERIFY2(qAbs((left + right) / 2.0 - 500) < 4,
             qPrintable(QStringLiteral("%1 to %2").arg(left).arg(right)));
  }

  void aDrawingDrawsItself() {
    Canvas canvas;
    UndoRedoManager history;
    DrawingTools tools(&canvas, &history);
    const ToolResult drawn = tools.call("draw", parse(R"({"objects":[
        {"type":"rectangle","x":50,"y":50,"width":300,"height":100,
         "stroke":"black","fill":"black","sketch":true},
        {"type":"line","points":[[50,250],[350,250]],"stroke":"black"},
        {"type":"text","x":50,"y":300,"text":"Written last",
         "stroke":"black"}]})"));
    QVERIFY2(!drawn.isError, qPrintable(textOf(drawn)));
    QList<QGraphicsItem *> items = canvas.scene()->items(Qt::AscendingOrder);
    items.erase(
        std::remove_if(items.begin(), items.end(),
                       [&canvas](QGraphicsItem *item) {
                         return item->parentItem() ||
                                !canvas.layerManager()->findLayerForItem(item);
                       }),
        items.end());
    QCOMPARE(items.size(), 3);

    const DocumentExporter document(canvas.layerManager(), nullptr, Qt::white);
    const QRectF area(0, 0, 400, 400);
    AnimationExporter film(document, area, QSize(401, 400));
    film.setSteps({{{items.at(0)}, 1, 1}, {{items.at(1), items.at(2)}, 3, 2}});
    const auto inkAt = [&film](qreal time) {
      const QImage frame = film.frameAt(time);
      qint64 ink = 0;
      for (int y = 0; y < frame.height(); ++y)
        for (int x = 0; x < frame.width(); ++x)
          ink += 255 - qGray(frame.pixel(x, y));
      return ink;
    };
    // Video cannot have an odd number of pixels.
    QCOMPARE(film.frameAt(0).size(), QSize(400, 400));
    QCOMPARE(inkAt(0), qint64(0));
    QCOMPARE(inkAt(0.9), qint64(0));
    qint64 before = 0;
    for (const qreal time : {1.2, 1.5, 2.0, 3.3, 4.0, 4.6, 5.0}) {
      const qint64 ink = inkAt(time);
      QVERIFY2(ink > before, qPrintable(QString::number(time)));
      before = ink;
    }
    QCOMPARE(inkAt(2.0), inkAt(2.9));
    // Finished, it is what any other export shows.
    QCOMPARE(film.frameAt(60),
             document.renderImage(area, QSize(400, 400), QImage::Format_RGB32));
  }

  void onlyAWebmStaysSeeThrough() {
    if (AnimationExporter::encoder().isEmpty())
      QSKIP("ffmpeg is not installed");
    Canvas canvas;
    UndoRedoManager history;
    DrawingTools tools(&canvas, &history);
    const ToolResult drawn = tools.call("draw", parse(R"({"objects":[
        {"type":"rectangle","x":30,"y":30,"width":40,"height":40,
         "stroke":"black","fill":"black"}]})"));
    QVERIFY2(!drawn.isError, qPrintable(textOf(drawn)));
    QTemporaryDir dir;

    struct Alpha {
      int corner = -1, middle = -1;
      QStringList warnings;
    };
    const auto filmed = [&](const QColor &page, const QString &name) {
      const DocumentExporter document(canvas.layerManager(), nullptr, page);
      const AnimationExporter film(document, QRectF(0, 0, 100, 100),
                                   QSize(100, 100));
      const ExportResult outcome = film.write(dir.filePath(name), 5, 0.4);
      Alpha alpha;
      if (!outcome.ok)
        return alpha;
      alpha.warnings = outcome.warnings;
      // Only libvpx reads the alpha of a VP9 video back.
      QStringList read{"-loglevel", "error"};
      if (name.endsWith(".webm"))
        read << "-c:v" << "libvpx-vp9";
      read << "-i" << dir.filePath(name) << "-frames:v" << "1" << "-f"
           << "rawvideo" << "-pix_fmt" << "rgba" << "-";
      QProcess decoder;
      decoder.start(AnimationExporter::encoder(), read);
      decoder.waitForFinished(-1);
      const QByteArray pixels = decoder.readAllStandardOutput();
      if (pixels.size() == 100 * 100 * 4) {
        alpha.corner = uchar(pixels.at(3));
        alpha.middle = uchar(pixels.at((50 * 100 + 50) * 4 + 3));
      }
      return alpha;
    };

    const Alpha webm = filmed(Qt::transparent, "clear.webm");
    QVERIFY2(webm.corner >= 0 && webm.corner < 10,
             qPrintable(QString::number(webm.corner)));
    QVERIFY2(webm.middle > 245, qPrintable(QString::number(webm.middle)));
    QVERIFY(webm.warnings.isEmpty());

    const Alpha mp4 = filmed(Qt::transparent, "clear.mp4");
    QCOMPARE(mp4.corner, 255);
    QCOMPARE(mp4.warnings.size(), 1);

    const Alpha white = filmed(Qt::white, "white.webm");
    QCOMPARE(white.corner, 255);
    QVERIFY(white.warnings.isEmpty());
  }

  void videosAreAskedForClearly() {
    QTemporaryDir dir;
    Client client;
    const auto film = [&](const char *steps, const QString &name = "a.mp4") {
      QJsonObject args = parse(steps);
      args["path"] = dir.filePath(name);
      args["hold"] = 0.2;
      args["fps"] = 10;
      return client.call("export_animation", args);
    };
    QVERIFY(film("{}").isError); // nothing drawn yet
    QVERIFY(!client
                 .call("draw", R"({"objects":[
        {"type":"rectangle","x":50,"y":50,"width":300,"height":100,
         "label":"Box"},
        {"type":"line","points":[[50,250],[350,250]]}]})")
                 .isError);
    QVERIFY(textOf(film("{}", "a.png")).contains(".mp4"));
    QVERIFY(client.call("export_animation", {{"path", "a.mp4"}}).isError);
    if (AnimationExporter::encoder().isEmpty())
      QSKIP("ffmpeg is not installed");

    const QString box = client.described()["Box"]["id"].toString();
    QVERIFY(textOf(film(R"({"steps":[{"ids":["nobody"]}]})"))
                .startsWith("steps[0]"));
    const QByteArray twice =
        QStringLiteral(R"({"steps":[{"ids":["%1"]},{"ids":["%1"]}]})")
            .arg(box)
            .toUtf8();
    QVERIFY(textOf(film(twice)).contains("earlier step"));

    ToolResult result = film("{}");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QVERIFY(QFileInfo(dir.filePath("a.mp4")).size() > 500);
    // The box with its label is one step, the line the other.
    QCOMPARE(result.data["steps"].toArray().size(), 2);
    const QByteArray timed =
        QStringLiteral(R"({"steps":[{"ids":["%1"],"at":0.5,"seconds":0.3}]})")
            .arg(box)
            .toUtf8();
    result = film(timed, "b.gif");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QCOMPARE(result.data["seconds"].toDouble(), 1.0);
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 2);

    // A text inside the box is its label, but a step can keep it for later.
    result = client.call("draw", R"({"objects":[
        {"type":"rectangle","x":50,"y":270,"width":300,"height":100},
        {"type":"text","x":200,"y":300,"align":"center","text":"later"}]})");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    const QJsonArray drawn = result.data["drawn"].toArray();
    QCOMPARE(drawn.size(), 2);
    const auto idAt = [&drawn](int i) {
      return drawn.at(i).isObject() ? drawn.at(i)["id"].toString()
                                    : drawn.at(i).toString();
    };
    const QString frame = idAt(0), later = idAt(1);
    QVERIFY(!later.isEmpty() && !frame.isEmpty() && later != frame);
    QCOMPARE(client.described()["later"]["id"].toString(), frame);
    const QByteArray inTurn =
        QStringLiteral(R"({"steps":[{"ids":["%1"],"seconds":0.2},
                          {"ids":["%2"],"at":0.6,"seconds":0.2}]})")
            .arg(frame, later)
            .toUtf8();
    result = film(inTurn, "c.gif");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QCOMPARE(result.data["seconds"].toDouble(), 1.0);
  }

  void handlesAreExplicit() {
    Client client;
    const QString first = client.drawing;
    const QString second =
        client
            .call("new_drawing", R"({"width":400,"height":300,
            "background":"black"})")
            .data["drawing"]
            .toString();
    QVERIFY(second != first);
    client.drawing = second;
    client.call("draw", R"({"objects":[{"type":"text","x":10,"y":10,
        "text":"white on black"}]})");
    QCOMPARE(client.described()["white on black"]["text_color"].toString(),
             QString("#ffffff"));
    QCOMPARE(pictureOf(client.call("view_drawing", "{}")).size(),
             QSize(800, 600));
    client.drawing = first;
    QVERIFY(client.described().isEmpty());
    QVERIFY(client.call("view_drawing", "{}").isError); // empty

    QCOMPARE(
        client.call("list_drawings", "{}").data["drawings"].toArray().size(),
        2);
    QVERIFY(!client.call("close_drawing", {{"drawing", second}}).isError);
    const ToolResult gone =
        client.call("describe_drawing", {{"drawing", second}});
    QVERIFY(gone.isError);
    QVERIFY(textOf(gone).contains("new_drawing"));
    // Nobody allows the window here.
    const ToolResult window =
        client.call("describe_drawing", R"({"drawing":"window"})");
    QVERIFY(window.isError);
    QVERIFY(textOf(window).contains("Let AI Assistants Draw Here"));
    QVERIFY(client.call("new_drawing", R"({"width":10})").isError);
    QVERIFY(client.call("new_drawing", R"({"background":"nope"})").isError);
  }

  // --------------------------------------------------------------- window
  void onlyItsOwnStepsAreUndone() {
    Canvas canvas;
    UndoRedoManager history;
    canvas.setUndoRedoManager(&history);
    canvas.resize(800, 600);
    DrawingTools tools(&canvas, &history);
    const QJsonObject box = parse(R"({"objects":[{"type":"rectangle","x":10,
        "y":10,"width":50,"height":50}]})");
    QVERIFY(!tools.call("draw", box).isError);
    auto *users = new QGraphicsRectItem(200, 200, 50, 50);
    canvas.scene()->addItem(users);
    canvas.addDrawAction(users);
    const ToolResult refused = tools.call("undo", {});
    QVERIFY(refused.isError);
    QVERIFY(textOf(refused).contains("user"));
    QVERIFY(users->scene());
    history.undo(); // the user takes theirs back
    QVERIFY(!tools.call("undo", {}).isError);
    QCOMPARE(int(history.undoCount()), 0);
    history.clear();
  }

  void theUsersSelectionAndToolSurvive() {
    Canvas canvas;
    UndoRedoManager history;
    canvas.setUndoRedoManager(&history);
    canvas.resize(800, 600);
    DrawingTools tools(&canvas, &history);
    tools.call("draw", parse(R"({"objects":[
      {"type":"rectangle","x":10,"y":10,"width":50,"height":50},
      {"type":"rectangle","x":110,"y":40,"width":50,"height":50},
      {"type":"rectangle","x":210,"y":90,"width":50,"height":50}]})"));
    QJsonArray ids;
    for (const QJsonValue &object :
         tools.call("describe_drawing", {}).data["objects"].toArray())
      ids.append(object.toObject()["id"]);
    canvas.setShape("Selection");
    QGraphicsItem *chosen = nullptr;
    for (QGraphicsItem *item : canvas.scene()->items())
      if (item->sceneBoundingRect().contains(35, 35) &&
          item->flags().testFlag(QGraphicsItem::ItemIsSelectable))
        chosen = item;
    QVERIFY(chosen);
    chosen->setSelected(true);
    QVERIFY(!tools
                 .call("arrange_objects", {{"action", "align_top"},
                                           {"ids", QJsonArray{ids[1], ids[2]}}})
                 .isError);
    QCOMPARE(canvas.scene()->selectedItems(), QList<QGraphicsItem *>{chosen});
    QVERIFY(chosen->sceneBoundingRect().contains(35, 35)); // not moved
    history.clear();
  }

  void clientsMayHoldBackTheEnvironment() {
#ifdef Q_OS_LINUX
    // The app has XDG_RUNTIME_DIR from the desktop; the server it is to be
    // reached from is often started without.
    const QByteArray before = qgetenv("XDG_RUNTIME_DIR");
    const QString usual = QString("/run/user/%1").arg(::getuid());
    if (!QFileInfo(usual).isDir())
      QSKIP("No runtime folder on this machine");
    qputenv("XDG_RUNTIME_DIR", usual.toUtf8());
    const QString app = WindowLink::defaultName();
    qunsetenv("XDG_RUNTIME_DIR");
    const QString server = WindowLink::defaultName();
    if (!before.isEmpty())
      qputenv("XDG_RUNTIME_DIR", before);
    QCOMPARE(server, app);
#endif
  }

  void theWindowIsReachedOverALocalSocket() {
    QTemporaryDir dir;
#ifdef Q_OS_UNIX
    const QString name = dir.filePath("link");
#else
    const QString name = QUuid::createUuid().toString(QUuid::WithoutBraces);
#endif
    QString busy;
    QStringList ran;
    WindowLink link(
        [&ran](const QString &tool, const QJsonObject &args) {
          ran.append(tool);
          return ToolResult::json({{"echo", args["drawing"]}});
        },
        [&busy]() { return busy; });
    link.setPatience(300);
    QVERIFY(!WindowClient::isThere(name));
    QVERIFY(link.listen(name));
#ifdef Q_OS_UNIX
    QCOMPARE(QFile::permissions(name) & (QFile::ReadOther | QFile::WriteOther |
                                         QFile::ReadGroup | QFile::WriteGroup),
             QFile::Permissions());
#endif

    // The client blocks, so it runs beside the event loop, as in real life.
    const auto ask = [&name](const QString &tool) {
      ToolResult result;
      std::unique_ptr<QThread> thread(QThread::create([&]() {
        result = WindowClient::call(name, tool, {{"drawing", "window"}}, 5000);
      }));
      thread->start();
      QElapsedTimer timer;
      timer.start();
      while (!thread->isFinished() && timer.elapsed() < 8000)
        QTest::qWait(5);
      thread->wait();
      return result;
    };
    ToolResult result = ask("describe_drawing");
    QVERIFY2(!result.isError, qPrintable(textOf(result)));
    QCOMPARE(result.data["echo"].toString(), QString("window"));

    // A second window cannot take over, and the first keeps working.
    WindowLink second(
        [](const QString &, const QJsonObject &) { return ToolResult(); },
        nullptr);
    QString why;
    QVERIFY(!second.listen(name, &why));
    QVERIFY(!why.isEmpty());
    QVERIFY(!ask("view_drawing").isError);

    // While the user is busy a call waits, then says so.
    busy = "the user is drawing or moving something";
    result = ask("draw");
    QVERIFY(result.isError);
    QVERIFY(textOf(result).contains(busy));
    QVERIFY(!ran.contains("draw"));
    QTimer::singleShot(120, this, [&busy]() { busy.clear(); });
    QVERIFY(!ask("draw").isError);
    QVERIFY(ran.contains("draw"));

    link.close();
    QVERIFY(ask("describe_drawing").isError);
    // A socket file left by a crash is no obstacle.
    QVERIFY(link.listen(name));
  }
};

QTEST_MAIN(TestMcp)
#include "test_mcp.moc"
