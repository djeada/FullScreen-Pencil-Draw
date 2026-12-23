/**
 * @file tool_result.cpp
 */
#include "tool_result.h"
#include <QBuffer>
#include <QJsonDocument>

ToolResult ToolResult::error(const QString &message) {
  ToolResult result;
  result.isError = true;
  result.addText(message);
  return result;
}

ToolResult ToolResult::json(const QJsonObject &data) {
  ToolResult result;
  result.data = data;
  result.addText(
      QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
  return result;
}

void ToolResult::addText(const QString &text) {
  content.append(QJsonObject{{"type", "text"}, {"text", text}});
}

void ToolResult::addImage(const QImage &image) {
  QByteArray png;
  QBuffer buffer(&png);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  content.append(QJsonObject{{"type", "image"},
                             {"data", QString::fromLatin1(png.toBase64())},
                             {"mimeType", "image/png"}});
}

QJsonObject ToolResult::toJson() const {
  return {{"content", content}, {"data", data}, {"isError", isError}};
}

ToolResult ToolResult::fromJson(const QJsonObject &object) {
  ToolResult result;
  result.content = object["content"].toArray();
  result.data = object["data"].toObject();
  result.isError = object["isError"].toBool();
  return result;
}
