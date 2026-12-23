/**
 * @file window_link.h
 * @brief How the MCP server reaches the drawing open in the app's window.
 *
 * An MCP client starts its own copy of this program (--mcp), which talks to
 * the running app over a local socket that only the same user can open. The
 * app listens only while the user has allowed it.
 */
#ifndef WINDOW_LINK_H
#define WINDOW_LINK_H

#include "tool_result.h"
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QTimer>
#include <functional>

class QLocalSocket;

/// In the app: runs the tools it is sent, one at a time.
class WindowLink : public QObject {
  Q_OBJECT

public:
  using Caller =
      std::function<ToolResult(const QString &tool, const QJsonObject &args)>;
  /// Why the drawing cannot be touched right now; empty if it can.
  using Busy = std::function<QString()>;

  WindowLink(Caller call, Busy busy, QObject *parent = nullptr);
  ~WindowLink() override;

  /// The socket's name: private to the user.
  static QString defaultName();

  /// Start listening. On failure @p why says so in words for the user.
  bool listen(const QString &name, QString *why = nullptr);
  void close();
  bool isListening() const { return server_.isListening(); }

  /// How long a call waits for the user to finish a drag or a dialog.
  void setPatience(int milliseconds) { patience_ = milliseconds; }

signals:
  /// An assistant used @p tool on the drawing.
  void used(const QString &tool);

private:
  struct Request {
    QPointer<QLocalSocket> from;
    QString tool;
    QJsonObject args;
    qint64 since = 0;
  };
  void read(QLocalSocket *socket);
  void runNext();
  static void send(QLocalSocket *socket, const ToolResult &result);

  Caller call_;
  Busy busy_;
  QLocalServer server_;
  QQueue<Request> waiting_;
  QTimer retry_;
  int patience_ = 10000;
  bool running_ = false;
};

/// In the server process: one call to the app.
namespace WindowClient {
/// Whether an app is listening under @p name.
bool isThere(const QString &name);
ToolResult call(const QString &name, const QString &tool,
                const QJsonObject &args, int timeoutMs = 60000);
} // namespace WindowClient

#endif // WINDOW_LINK_H
