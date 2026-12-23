/**
 * @file mcp_server.cpp
 */
#include "mcp_server.h"
#include "json_schema.h"
#include <QJsonDocument>
#include <QStringList>

namespace {

constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kUnsupportedVersion = -32022;

const QString kVersionKey =
    QStringLiteral("io.modelcontextprotocol/protocolVersion");
const QString kCapabilitiesKey =
    QStringLiteral("io.modelcontextprotocol/clientCapabilities");
const QString kServerKey = QStringLiteral("io.modelcontextprotocol/serverInfo");

QJsonObject serverInfo() {
  return {{"name", "fullscreen-pencil-draw"},
          {"title", "FullScreen Pencil Draw"},
          {"version", "0.1"}};
}

QJsonObject makeError(int code, const QString &message,
                      const QJsonObject &data = {}) {
  QJsonObject error{{"code", code}, {"message", message}};
  if (!data.isEmpty())
    error["data"] = data;
  return error;
}

QJsonObject failure(const QJsonValue &id, const QJsonObject &error) {
  return {{"jsonrpc", "2.0"}, {"id", id}, {"error", error}};
}

QByteArray line(const QJsonValue &value) {
  const QJsonDocument document = value.isArray()
                                     ? QJsonDocument(value.toArray())
                                     : QJsonDocument(value.toObject());
  return document.toJson(QJsonDocument::Compact); // has no newlines
}

} // namespace

QStringList McpServer::modernVersions() {
  return {QStringLiteral("2026-07-28")};
}

QStringList McpServer::legacyVersions() {
  return {QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"),
          QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05")};
}

McpServer::McpServer(QJsonArray tools, QString instructions, Caller call)
    : tools_(std::move(tools)), instructions_(std::move(instructions)),
      call_(std::move(call)) {}

QByteArray McpServer::handle(const QByteArray &input) {
  if (input.trimmed().isEmpty())
    return {};
  QJsonParseError parse;
  const QJsonDocument document = QJsonDocument::fromJson(input, &parse);
  if (parse.error != QJsonParseError::NoError)
    return line(failure(
        QJsonValue::Null,
        makeError(kParseError,
                  QStringLiteral("Not JSON: %1").arg(parse.errorString()))));
  if (document.isArray()) { // batches, which 2025-03-26 had
    QJsonArray replies;
    for (const QJsonValue &one : document.array()) {
      const QJsonObject answer = reply(one.toObject());
      if (!answer.isEmpty())
        replies.append(answer);
    }
    return replies.isEmpty() ? QByteArray() : line(replies);
  }
  const QJsonObject answer = reply(document.object());
  return answer.isEmpty() ? QByteArray() : line(answer);
}

QJsonObject McpServer::reply(const QJsonObject &message) {
  const QJsonValue id = message["id"];
  const bool wantsReply = message.contains("id");
  if (message["jsonrpc"].toString() != QLatin1String("2.0") ||
      !message["method"].isString()) {
    // Answers to requests are not expected: this server sends none.
    if (message.contains("result") || message.contains("error"))
      return {};
    return failure(id.isString() || id.isDouble() ? id : QJsonValue::Null,
                   makeError(kInvalidRequest,
                             QStringLiteral("Not a JSON-RPC 2.0 request")));
  }
  if (!wantsReply) // notifications: initialized, cancelled, ...
    return {};
  if (!id.isString() && !id.isDouble())
    return failure(QJsonValue::Null,
                   makeError(kInvalidRequest,
                             QStringLiteral("The id must be a string or a "
                                            "number")));

  const QString method = message["method"].toString();
  const QJsonObject params = message["params"].toObject();
  const QJsonObject meta = params["_meta"].toObject();
  const bool modern = meta.contains(kVersionKey);
  QJsonObject error;
  if (modern) {
    const QString version = meta[kVersionKey].toString();
    if (!modernVersions().contains(version)) {
      error = makeError(
          kUnsupportedVersion, QStringLiteral("Unsupported protocol version"),
          {{"supported",
            QJsonArray::fromStringList(modernVersions() + legacyVersions())},
           {"requested", version}});
    } else if (!meta[kCapabilitiesKey].isObject()) {
      error = makeError(kInvalidParams,
                        QStringLiteral("_meta lacks %1").arg(kCapabilitiesKey));
    }
  } else if (!legacy_ && method != QLatin1String("initialize") &&
             method != QLatin1String("ping")) {
    error =
        makeError(kInvalidParams,
                  QStringLiteral("_meta lacks %1 (or open with \"initialize\")")
                      .arg(kVersionKey));
  }

  QJsonObject result;
  if (error.isEmpty())
    result = dispatch(method, params, modern, error);
  if (!error.isEmpty())
    return failure(id, error);
  if (modern) {
    result["resultType"] = "complete";
    result["_meta"] = QJsonObject{{kServerKey, serverInfo()}};
  }
  return {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
}

QJsonObject McpServer::dispatch(const QString &method,
                                const QJsonObject &params, bool modern,
                                QJsonObject &error) {
  const QJsonObject capabilities{{"tools", QJsonObject()}};
  // The tools are the same for everyone, for as long as the program runs.
  const auto cacheable = [modern](QJsonObject result) {
    if (modern) {
      result["ttlMs"] = 3600000;
      result["cacheScope"] = "public";
    }
    return result;
  };

  if (modern && method == QLatin1String("server/discover"))
    return cacheable(
        {{"supportedVersions",
          QJsonArray::fromStringList(modernVersions() + legacyVersions())},
         {"capabilities", capabilities},
         {"instructions", instructions_}});
  if (!modern && method == QLatin1String("initialize")) {
    legacy_ = true;
    const QString wanted = params["protocolVersion"].toString();
    return {{"protocolVersion", legacyVersions().contains(wanted)
                                    ? wanted
                                    : legacyVersions().first()},
            {"capabilities", capabilities},
            {"serverInfo", serverInfo()},
            {"instructions", instructions_}};
  }
  if (!modern && method == QLatin1String("ping"))
    return {};
  if (method == QLatin1String("tools/list"))
    return cacheable({{"tools", tools_}});
  if (method == QLatin1String("tools/call"))
    return callTool(params, modern, error);
  error = makeError(kMethodNotFound,
                    QStringLiteral("Method not found: %1").arg(method));
  return {};
}

QJsonObject McpServer::callTool(const QJsonObject &params, bool modern,
                                QJsonObject &error) {
  Q_UNUSED(modern);
  const QString name = params["name"].toString();
  QJsonObject tool;
  for (const QJsonValue &one : std::as_const(tools_))
    if (one.toObject()["name"].toString() == name)
      tool = one.toObject();
  const QJsonValue arguments = params["arguments"];
  if (tool.isEmpty() || !(arguments.isObject() || arguments.isUndefined())) {
    error = makeError(kInvalidParams,
                      tool.isEmpty()
                          ? QStringLiteral("Unknown tool: %1").arg(name)
                          : QStringLiteral("arguments must be an object"));
    return {};
  }
  const QJsonObject args = arguments.toObject();
  const QString wrong =
      JsonSchema::problem(args, tool["inputSchema"].toObject());
  const ToolResult outcome =
      wrong.isEmpty() ? call_(name, args) : ToolResult::error(wrong);
  QJsonObject result{{"content", outcome.content},
                     {"isError", outcome.isError}};
  if (!outcome.data.isEmpty())
    result["structuredContent"] = outcome.data;
  return result;
}
