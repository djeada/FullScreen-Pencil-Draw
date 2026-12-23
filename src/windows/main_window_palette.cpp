/**
 * @file main_window_palette.cpp
 * @brief MainWindow: every command, tool and symbol by name (Ctrl+K).
 */
#include "../widgets/architecture_elements.h"
#include "../widgets/canvas.h"
#include "../widgets/command_palette.h"
#include "../widgets/electronics_elements.h"
#include "../widgets/element_factory.h"
#include "../widgets/tool_panel.h"
#include "main_window.h"
#include <QMenuBar>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#ifdef HAVE_QT_PDF
#include "../widgets/pdf_viewer.h"
#include <QFrame>
#endif

namespace {

QString withoutMnemonic(QString text) {
  static const QRegularExpression single(QStringLiteral("&(?!&)"));
  return text.remove(single).replace(QLatin1String("&&"), QLatin1String("&"));
}

} // namespace

void MainWindow::showCommandPalette() {
  if (dragInProgress())
    return;
  QList<PaletteCommand> commands;
  QSet<QString> names;
  const auto runAction = [](QAction *action) {
    return [action = QPointer<QAction>(action)]() {
      if (action && action->isEnabled())
        action->trigger();
    };
  };

  // Tools: described by their tooltip, "Draw freehand (P)".
  static const QRegularExpression keys(
      QStringLiteral("^(.*?)\\s*\\(([^()]*)\\)\\s*(:.*)?$"));
  for (QAction *action : _toolPanel->toolActions()) {
    QString name = action->toolTip().section(QLatin1Char('\n'), 0, 0), key;
    if (const QRegularExpressionMatch match = keys.match(name);
        match.hasMatch()) {
      name = match.captured(1);
      key = match.captured(2);
    }
    if (name.isEmpty() || names.contains(name))
      continue;
    names.insert(name);
    // The button says "Pen", which is what people will type.
    commands.append({name, tr("Tool"), key, runAction(action), action->text()});
  }

  const std::function<void(QMenu *, const QString &)> collect =
      [&](QMenu *menu, const QString &path) {
        for (QAction *action : menu->actions()) {
          const QString name = withoutMnemonic(action->text());
          if (QMenu *inner = action->menu()) {
            collect(inner, path + QStringLiteral(" > ") + name);
            continue;
          }
          if (action->isSeparator() || !action->isEnabled() ||
              !action->isVisible() || action == _paletteAction)
            continue;
          commands.append(
              {name, path,
               action->shortcut().toString(QKeySequence::NativeText),
               runAction(action)});
        }
      };
  for (QAction *top : menuBar()->actions())
    if (top->menu())
      collect(top->menu(), withoutMnemonic(top->text()));

  static const QList<QPair<QString, QString>> symbols = [] {
    QList<QPair<QString, QString>> list; // id, name
    for (const QString &id : diagramElementIds()) {
      const std::unique_ptr<QGraphicsItem> item(createDiagramElement(id));
      if (const auto *a = dynamic_cast<ArchitectureElementItem *>(item.get()))
        list.append({id, a->label()});
      else if (const auto *e =
                   dynamic_cast<ElectronicsElementItem *>(item.get()))
        list.append({id, e->label()});
    }
    return list;
  }();
  for (const auto &[id, label] : symbols)
    commands.append({label, tr("Symbol"), QString(),
                     [this, id = id]() { _canvas->placeElement(id); }});

  // What was used last comes first.
  for (qsizetype i = _recentCommands.size(); i-- > 0;)
    for (int c = 0; c < commands.size(); ++c)
      if (commands.at(c).name == _recentCommands.at(i)) {
        commands.move(c, 0);
        break;
      }

  CommandPalette palette(commands, this);
  if (palette.exec() != QDialog::Accepted || !palette.chosen())
    return;
  _recentCommands.removeAll(palette.chosenName());
  _recentCommands.prepend(palette.chosenName());
  while (_recentCommands.size() > 5)
    _recentCommands.removeLast();
  // Once the palette is gone: the command may open a dialog of its own.
  QTimer::singleShot(0, this, palette.chosen());
}

void MainWindow::onFind() {
#ifdef HAVE_QT_PDF
  if (_pdfPanel && _pdfPanel->isVisible() && _pdfViewer) {
    _pdfViewer->openSearch();
    return;
  }
#endif
  _canvas->openFind();
}
