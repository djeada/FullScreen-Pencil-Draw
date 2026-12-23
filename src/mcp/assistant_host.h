/**
 * @file assistant_host.h
 * @brief The drawings an MCP client has open, by handle.
 */
#ifndef ASSISTANT_HOST_H
#define ASSISTANT_HOST_H

#include "tool_result.h"
#include <map>
#include <memory>

class AssistantHost {
public:
  /// @p windowName is where the app listens (see WindowLink).
  explicit AssistantHost(QString windowName);
  ~AssistantHost();

  ToolResult call(const QString &tool, const QJsonObject &args);

  static constexpr int kMostDrawings = 32;

private:
  struct Drawing;
  ToolResult create(const QJsonObject &args);
  ToolResult open(const QString &path);
  ToolResult list() const;
  std::unique_ptr<Drawing> makeDrawing() const;
  QString keep(std::unique_ptr<Drawing> drawing);

  QString windowName_;
  std::map<QString, std::unique_ptr<Drawing>> drawings_;
  int lastNumber_ = 0;
};

/// Serve MCP on standard input and output until the input ends.
int runMcpServer();

#endif // ASSISTANT_HOST_H
