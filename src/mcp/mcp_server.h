/**
 * @file mcp_server.h
 * @brief Model Context Protocol, without the transport.
 *
 * Speaks the stateless protocol (2026-07-28), where every request names its
 * version, and the older ones that open with "initialize", which clients in
 * use today still send. One message in, at most one message out.
 *
 * https://modelcontextprotocol.io/specification/2026-07-28
 */
#ifndef MCP_SERVER_H
#define MCP_SERVER_H

#include "tool_result.h"
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <functional>

class McpServer {
public:
  using Caller =
      std::function<ToolResult(const QString &tool, const QJsonObject &args)>;

  /// @p tools as shown to clients; @p call runs one after its arguments have
  /// been checked against its schema.
  McpServer(QJsonArray tools, QString instructions, Caller call);

  /// The reply to one line of input; empty if it wants none.
  QByteArray handle(const QByteArray &line);

  static QStringList modernVersions();
  static QStringList legacyVersions();

private:
  QJsonObject reply(const QJsonObject &message);
  QJsonObject dispatch(const QString &method, const QJsonObject &params,
                       bool modern, QJsonObject &error);
  QJsonObject callTool(const QJsonObject &params, bool modern,
                       QJsonObject &error);

  QJsonArray tools_;
  QString instructions_;
  Caller call_;
  bool legacy_ = false; ///< the client opened with "initialize"
};

#endif // MCP_SERVER_H
