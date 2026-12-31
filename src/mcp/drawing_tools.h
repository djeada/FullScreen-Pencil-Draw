/**
 * @file drawing_tools.h
 * @brief The tools an AI assistant uses on one drawing.
 *
 * Works on a Canvas through the same items, layers and undo history as the
 * mouse does, whether that canvas is the one in the app's window or one
 * nobody sees. Arguments have been checked against resources/mcp_tools.json
 * before they get here; what a schema cannot say is checked here, before
 * anything is changed.
 */
#ifndef DRAWING_TOOLS_H
#define DRAWING_TOOLS_H

#include "tool_result.h"
#include <QHash>
#include <QList>
#include <QRectF>
#include <QSet>
#include <functional>
#include <memory>

class Canvas;
class ItemId;
class QGraphicsItem;
class UndoRedoManager;

class DrawingTools {
public:
  /// @p canvas and @p history must outlive this object.
  DrawingTools(Canvas *canvas, UndoRedoManager *history);

  /// The drawing is in front of the user, who may be using it.
  void setInWindow(std::function<void()> undo, std::function<void()> redo);

  /// Why the drawing must not be changed right now; empty if it may be.
  QString busyReason() const;

  /// Start afresh with the project or picture at @p path.
  ToolResult open(const QString &path);

  /// Run a tool that takes a "drawing" (which is not looked at here).
  ToolResult call(const QString &tool, const QJsonObject &args);

  /// The tools as an MCP client is shown them.
  static QJsonArray catalogue();
  static QString instructions();
  static ToolResult listSymbols();
  /// A colour name or #rrggbb; "none" and "transparent" are see-through.
  static bool parseColor(const QString &text, QColor *color);

private:
  struct Look;
  struct Snapshot;
  struct Label;

  ToolResult describe(const QJsonObject &args);
  ToolResult view(const QJsonObject &args);
  ToolResult save(const QJsonObject &args);
  ToolResult animate(const QJsonObject &args);
  ToolResult draw(const QJsonObject &args);
  ToolResult drawDiagram(const QJsonObject &args);
  ToolResult edit(const QJsonObject &args);
  ToolResult remove(const QJsonObject &args);
  ToolResult arrange(const QJsonObject &args);
  ToolResult editArea(const QJsonObject &args);
  ToolResult undo(int steps);
  ToolResult redo(int steps);

  /// Run @p change as one undo step marked as the assistant's.
  ToolResult asOneStep(const std::function<ToolResult()> &change);
  /// Run @p command with exactly @p items selected.
  void withSelection(const QList<QGraphicsItem *> &items,
                     const std::function<void()> &command);

  QList<QGraphicsItem *> objects() const;
  QString idOf(QGraphicsItem *item) const;
  QHash<QString, QGraphicsItem *> objectsById() const;
  /// The objects called @p ids; says in @p error which is unknown or locked.
  QList<QGraphicsItem *> find(const QJsonArray &ids, bool toChange,
                              QString *error) const;
  QJsonObject summary(QGraphicsItem *item, const QList<QGraphicsItem *> &all,
                      QGraphicsItem *label) const;

  /// What looks untidy about @p changed, for the reply.
  void addProblems(QJsonObject &reply,
                   const QList<QGraphicsItem *> &changed) const;
  /// @p box, made larger if @p words would stick out of the shape.
  static QRectF roomForLabel(const QString &type, const QRectF &box,
                             const QString &words, const QFont &font,
                             const Look &look);

  QColor ink() const; ///< stands out from the background
  static QString parseLook(const QJsonObject &from, Look *look);
  QGraphicsItem *add(QGraphicsItem *item);
  QGraphicsItem *addShape(const QString &type, const QRectF &rect,
                          const Look &look);
  QGraphicsItem *addConnector(const QLineF &line, bool head, const Look &look);
  QGraphicsItem *addLabel(QGraphicsItem *owner, const QString &words,
                          const Look &look);
  /// Put @p label where it belongs on its shape or line.
  void placeLabel(QGraphicsItem *label, QGraphicsItem *owner) const;
  /// The words on new arrows, once everything they could cover is there.
  void settleLineLabels(const QList<QGraphicsItem *> &connectors) const;
  static void applyLook(QGraphicsItem *item, const Look &look);
  /// Record what changed since @p before was taken.
  void recordChange(const Snapshot &before);
  void showUser(const QRectF &area);
  /// Why no file may be written at @p path; empty if one may.
  QString pathProblem(const QString &path, bool overwrite) const;

  Canvas *canvas_;
  UndoRedoManager *history_;
  std::function<void()> undo_, redo_;
  bool inWindow_ = false;
  std::shared_ptr<QString> said_; ///< the canvas's last status message
  QSet<QString> written_;         ///< files this drawing was saved to
};

#endif // DRAWING_TOOLS_H
