/**
 * @file tool_result.h
 * @brief What a tool offered to AI assistants answers.
 */
#ifndef TOOL_RESULT_H
#define TOOL_RESULT_H

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

struct ToolResult {
  QJsonArray content;   ///< MCP content blocks (text, images)
  QJsonObject data;     ///< the same facts, for programs; may be empty
  bool isError = false; ///< the text says what went wrong and what to do

  /// Something the assistant can correct and try again.
  static ToolResult error(const QString &message);
  /// Facts, sent both as text and as structured content.
  static ToolResult json(const QJsonObject &data);
  void addText(const QString &text);
  void addImage(const QImage &image);

  // Between the app's window and the server process
  QJsonObject toJson() const;
  static ToolResult fromJson(const QJsonObject &object);
};

#endif // TOOL_RESULT_H
