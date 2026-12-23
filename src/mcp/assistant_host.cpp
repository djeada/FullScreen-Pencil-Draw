/**
 * @file assistant_host.cpp
 */
#include "assistant_host.h"
#include "../core/undo_redo_manager.h"
#include "../widgets/canvas.h"
#include "drawing_tools.h"
#include "mcp_server.h"
#include "window_link.h"
#include <QCoreApplication>
#include <QThread>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace {
const QString kWindow = QStringLiteral("window");
}

struct AssistantHost::Drawing {
  // The canvas refers to its history while it is taken down.
  UndoRedoManager history;
  Canvas canvas;
  DrawingTools tools{&canvas, &history};
  QString path; ///< of the file it was opened from

  Drawing() {
    canvas.setUnattended(true);
    canvas.setUndoRedoManager(&history);
    canvas.resize(1200, 900);
    canvas.setShape(QStringLiteral("Selection"));
  }
  ~Drawing() { history.clear(); }
};

AssistantHost::AssistantHost(QString windowName)
    : windowName_(std::move(windowName)) {}
AssistantHost::~AssistantHost() = default;

QString AssistantHost::keep(std::unique_ptr<Drawing> drawing) {
  const QString handle = QStringLiteral("d%1").arg(++lastNumber_);
  drawings_[handle] = std::move(drawing);
  return handle;
}

ToolResult AssistantHost::create(const QJsonObject &args) {
  QColor background = Qt::white;
  if (args.contains("background") &&
      !DrawingTools::parseColor(args["background"].toString(), &background))
    return ToolResult::error(
        QStringLiteral("background \"%1\" is not a colour. Use a name, "
                       "#rrggbb or \"transparent\".")
            .arg(args["background"].toString()));
  if (args.contains("width") != args.contains("height"))
    return ToolResult::error(
        QStringLiteral("Give both width and height, or neither."));
  auto drawing = std::make_unique<Drawing>();
  const bool page = args.contains("width");
  drawing->canvas.newDrawing(
      page ? QSize(args["width"].toInt(), args["height"].toInt()) : QSize(),
      background);
  QJsonObject about{{"drawing", keep(std::move(drawing))}};
  if (page) {
    about["width"] = args["width"];
    about["height"] = args["height"];
  }
  return ToolResult::json(about);
}

ToolResult AssistantHost::open(const QString &path) {
  auto drawing = std::make_unique<Drawing>();
  const ToolResult opened = drawing->tools.open(path);
  if (opened.isError)
    return opened;
  drawing->path = path;
  QJsonObject about{{"path", path}};
  if (drawing->canvas.hasPage()) {
    const QRectF page = drawing->canvas.scene()->sceneRect();
    about["width"] = page.width();
    about["height"] = page.height();
  }
  about["drawing"] = keep(std::move(drawing));
  ToolResult result = ToolResult::json(about);
  for (const QJsonValue &note : opened.content)
    result.content.append(note);
  return result;
}

ToolResult AssistantHost::list() const {
  QJsonArray open;
  for (const auto &[handle, drawing] : drawings_) {
    QJsonObject about{{"drawing", handle}};
    if (!drawing->path.isEmpty())
      about["opened_from"] = drawing->path;
    open.append(about);
  }
  return ToolResult::json(
      {{"drawings", open},
       {"window_can_be_reached", WindowClient::isThere(windowName_)}});
}

ToolResult AssistantHost::call(const QString &tool, const QJsonObject &args) {
  const bool opens = tool == QLatin1String("new_drawing") ||
                     tool == QLatin1String("open_drawing");
  if (opens && drawings_.size() >= std::size_t(kMostDrawings))
    return ToolResult::error(
        QStringLiteral("%1 drawings are open already; close_drawing those "
                       "that are done.")
            .arg(kMostDrawings));
  if (tool == QLatin1String("new_drawing"))
    return create(args);
  if (tool == QLatin1String("open_drawing"))
    return open(args["path"].toString());
  if (tool == QLatin1String("list_drawings"))
    return list();
  if (tool == QLatin1String("list_symbols"))
    return DrawingTools::listSymbols();

  const QString handle = args["drawing"].toString();
  if (handle == kWindow) {
    if (tool == QLatin1String("close_drawing"))
      return ToolResult::error(
          QStringLiteral("Only the user can close the window."));
    return WindowClient::call(windowName_, tool, args);
  }
  const auto found = drawings_.find(handle);
  if (found == drawings_.end())
    return ToolResult::error(
        QStringLiteral("There is no drawing \"%1\". Drawings are gone once "
                       "closed or when the program was started anew; see "
                       "list_drawings, or make one with new_drawing.")
            .arg(handle));
  if (tool == QLatin1String("close_drawing")) {
    drawings_.erase(found);
    return ToolResult::json({{"closed", handle}});
  }
  return found->second->tools.call(tool, args);
}

int runMcpServer() {
#ifdef Q_OS_WIN
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  AssistantHost host(WindowLink::defaultName());
  McpServer server(DrawingTools::catalogue(), DrawingTools::instructions(),
                   [&host](const QString &tool, const QJsonObject &args) {
                     return host.call(tool, args);
                   });

  // Reading blocks (and pipes cannot be watched on Windows), so it has a
  // thread of its own; messages are answered here, in order.
  QThread *reader = QThread::create([&server]() {
    std::string text;
    while (std::getline(std::cin, text)) {
      const QByteArray line = QByteArray::fromStdString(text);
      QMetaObject::invokeMethod(
          qApp,
          [&server, line]() {
            const QByteArray reply = server.handle(line);
            if (reply.isEmpty())
              return;
            std::fwrite(reply.constData(), 1, std::size_t(reply.size()),
                        stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
          },
          Qt::QueuedConnection);
    }
    // What was asked before the end is still answered.
    QMetaObject::invokeMethod(
        qApp, []() { QCoreApplication::quit(); }, Qt::QueuedConnection);
  });
  reader->start();
  const int code = QCoreApplication::exec();
  // Should the loop end while input is still open (a signal, say), the
  // thread is stuck in a read that nothing can interrupt.
  if (!reader->wait(200))
    std::_Exit(code);
  delete reader;
  return code;
}
