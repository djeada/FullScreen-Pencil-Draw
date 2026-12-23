/**
 * @file window_link.cpp
 */
#include "window_link.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QStandardPaths>
#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

namespace {
constexpr int kLongestRequest = 16 * 1024 * 1024;

QByteArray toLine(const QJsonObject &object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
}
} // namespace

QString WindowLink::defaultName() {
  const QString file = QStringLiteral("fullscreen-pencil-draw-assistant");
#ifdef Q_OS_UNIX
  // A folder nobody else can write to, so nobody can pose as the app.
  QString folder;
#ifdef Q_OS_LINUX
  // Many MCP clients start servers without XDG_RUNTIME_DIR. Qt would then use
  // another folder than the app does, which has it from the desktop.
  if (qEnvironmentVariableIsEmpty("XDG_RUNTIME_DIR")) {
    const QFileInfo usual(QStringLiteral("/run/user/%1").arg(::getuid()));
    if (usual.isDir() && usual.ownerId() == ::getuid())
      folder = usual.filePath();
  }
#endif
  if (folder.isEmpty())
    folder = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (!folder.isEmpty())
    return QDir(folder).filePath(file);
#endif
  const QByteArray user = QCryptographicHash::hash(QDir::homePath().toUtf8(),
                                                   QCryptographicHash::Sha256);
  return file + QLatin1Char('-') + QString::fromLatin1(user.toHex().left(16));
}

WindowLink::WindowLink(Caller call, Busy busy, QObject *parent)
    : QObject(parent), call_(std::move(call)), busy_(std::move(busy)) {
  server_.setSocketOptions(QLocalServer::UserAccessOption);
  connect(&server_, &QLocalServer::newConnection, this, [this]() {
    while (QLocalSocket *socket = server_.nextPendingConnection()) {
      connect(socket, &QLocalSocket::readyRead, this,
              [this, socket]() { read(socket); });
      connect(socket, &QLocalSocket::disconnected, socket,
              &QObject::deleteLater);
    }
  });
  retry_.setInterval(100);
  connect(&retry_, &QTimer::timeout, this, &WindowLink::runNext);
}

WindowLink::~WindowLink() { close(); }

bool WindowLink::listen(const QString &name, QString *why) {
  if (server_.isListening())
    return true;
  if (WindowClient::isThere(name)) {
    if (why)
      *why = tr("Assistants are already connected to another window of this "
                "app.");
    return false;
  }
  QLocalServer::removeServer(name); // left behind by a crash
  if (server_.listen(name))
    return true;
  if (why)
    *why = tr("Could not open the connection for assistants: %1")
               .arg(server_.errorString());
  return false;
}

void WindowLink::close() {
  retry_.stop();
  for (const Request &request : std::as_const(waiting_))
    send(request.from, ToolResult::error(tr("The user has ended access to the "
                                            "window.")));
  waiting_.clear();
  server_.close();
  // Connections already made end too.
  for (QLocalSocket *socket : server_.findChildren<QLocalSocket *>())
    socket->disconnectFromServer();
}

void WindowLink::read(QLocalSocket *socket) {
  while (socket->canReadLine()) {
    const QJsonObject request =
        QJsonDocument::fromJson(socket->readLine()).object();
    if (!request["tool"].isString()) {
      send(socket, ToolResult::error(tr("Not a request.")));
      continue;
    }
    waiting_.enqueue({socket, request["tool"].toString(),
                      request["args"].toObject(),
                      QDateTime::currentMSecsSinceEpoch()});
  }
  if (socket->bytesAvailable() > kLongestRequest)
    socket->abort();
  runNext();
}

void WindowLink::runNext() {
  if (running_) // a tool that lets events through must not start another
    return;
  while (!waiting_.isEmpty()) {
    if (!waiting_.head().from) { // hung up
      waiting_.dequeue();
      continue;
    }
    const QString busy = busy_ ? busy_() : QString();
    if (!busy.isEmpty()) {
      const qint64 waited =
          QDateTime::currentMSecsSinceEpoch() - waiting_.head().since;
      if (waited < patience_) {
        retry_.start();
        return;
      }
      send(waiting_.dequeue().from,
           ToolResult::error(
               tr("The window is busy: %1. Try again shortly.").arg(busy)));
      continue;
    }
    const Request request = waiting_.dequeue();
    running_ = true;
    const ToolResult result = call_(request.tool, request.args);
    running_ = false;
    send(request.from, result);
    emit used(request.tool);
  }
  retry_.stop();
}

void WindowLink::send(QLocalSocket *socket, const ToolResult &result) {
  if (!socket)
    return;
  socket->write(toLine(result.toJson()));
  socket->flush();
}

namespace WindowClient {

bool isThere(const QString &name) {
  QLocalSocket socket;
  socket.connectToServer(name);
  return socket.waitForConnected(500);
}

ToolResult call(const QString &name, const QString &tool,
                const QJsonObject &args, int timeoutMs) {
  QLocalSocket socket;
  socket.connectToServer(name);
  if (!socket.waitForConnected(2000))
    return ToolResult::error(QStringLiteral(
        "The app's window cannot be reached. Ask the user to open FullScreen "
        "Pencil Draw and turn on Help > Let AI Assistants Draw Here, or work "
        "on a drawing of your own with new_drawing."));
  socket.write(toLine({{"tool", tool}, {"args", args}}));
  QElapsedTimer timer;
  timer.start();
  while (!socket.canReadLine()) {
    const int left = timeoutMs - int(timer.elapsed());
    if (left <= 0)
      return ToolResult::error(
          QStringLiteral("The app did not answer in time."));
    if (!socket.waitForReadyRead(left) &&
        socket.state() != QLocalSocket::ConnectedState && !socket.canReadLine())
      return ToolResult::error(QStringLiteral(
          "The app was closed, or the user ended access to its window."));
  }
  return ToolResult::fromJson(
      QJsonDocument::fromJson(socket.readLine()).object());
}

} // namespace WindowClient
