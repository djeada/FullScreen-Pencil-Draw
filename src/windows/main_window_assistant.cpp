/**
 * @file main_window_assistant.cpp
 * @brief MainWindow: letting AI assistants use the drawing (see docs/MCP.md).
 */
#include "../core/app_constants.h"
#include "../mcp/drawing_tools.h"
#include "../mcp/window_link.h"
#include "../widgets/canvas.h"
#include "main_window.h"
#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QVBoxLayout>

namespace {
const QString kAllowedKey = QStringLiteral("assistant/allowed");

/// The program as a client has to start it.
QString programPath() {
  const QString image = qEnvironmentVariable("APPIMAGE");
  return QDir::toNativeSeparators(
      image.isEmpty() ? QCoreApplication::applicationFilePath() : image);
}
} // namespace

void MainWindow::setAssistantsAllowed(bool allowed) {
  if (allowed) {
    if (!_assistantTools) {
      _assistantTools =
          std::make_unique<DrawingTools>(_canvas, _undoRedoManager.get());
      _assistantTools->setInWindow([this]() { performUndo(); },
                                   [this]() { performRedo(); });
    }
    _assistantLink = std::make_unique<WindowLink>(
        [this](const QString &tool, const QJsonObject &args) {
          return _assistantTools->call(tool, args);
        },
        [this]() { return _assistantTools->busyReason(); });
    connect(_assistantLink.get(), &WindowLink::used, this,
            [this](const QString &tool) {
              if (tool == QLatin1String("describe_drawing") ||
                  tool == QLatin1String("view_drawing"))
                statusBar()->showMessage(
                    tr("An assistant looked at the drawing"), 3000);
              else if (tool == QLatin1String("save_drawing"))
                statusBar()->showMessage(tr("An assistant saved a copy"), 5000);
              else
                statusBar()->showMessage(
                    tr("An assistant changed the drawing (Ctrl+Z undoes it)"),
                    5000);
            });
    QString why;
    if (!_assistantLink->listen(WindowLink::defaultName(), &why)) {
      _assistantLink.reset();
      const QSignalBlocker blocker(_assistantAction);
      _assistantAction->setChecked(false);
      statusBar()->showMessage(why, 8000);
      return;
    }
  } else {
    _assistantLink.reset();
  }

  if (!_assistantLabel) {
    _assistantLabel = new QLabel(tr("Assistants can draw here"), this);
    _assistantLabel->setObjectName("assistantStatus");
    _assistantLabel->setContentsMargins(8, 0, 8, 0);
    _assistantLabel->setToolTip(
        tr("Turn this off with Help > Let AI Assistants Draw Here"));
    statusBar()->addPermanentWidget(_assistantLabel);
  }
  _assistantLabel->setVisible(allowed);
  QSettings(AppConstants::OrganizationName, AppConstants::ApplicationName)
      .setValue(kAllowedKey, allowed);
}

void MainWindow::restoreAssistantAccess() {
  if (QSettings(AppConstants::OrganizationName, AppConstants::ApplicationName)
          .value(kAllowedKey, false)
          .toBool())
    _assistantAction->setChecked(true);
}

void MainWindow::showAssistantSetup() {
  const QString program = programPath();
  const QString command =
      QStringLiteral("claude mcp add pencil-draw -- \"%1\" --mcp").arg(program);
  // Written out, so that the command comes first, as people expect.
  const QString quoted =
      QString::fromUtf8(
          QJsonDocument(QJsonArray{program}).toJson(QJsonDocument::Compact))
          .mid(1)
          .chopped(1);
  const QString config = QStringLiteral("{\n"
                                        "  \"mcpServers\": {\n"
                                        "    \"pencil-draw\": {\n"
                                        "      \"command\": %1,\n"
                                        "      \"args\": [\"--mcp\"]\n"
                                        "    }\n"
                                        "  }\n"
                                        "}")
                             .arg(quoted);

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Connect an AI Assistant"));
  auto *layout = new QVBoxLayout(&dialog);
  const auto addText = [&](const QString &text) {
    auto *label = new QLabel(text, &dialog);
    label->setWordWrap(true);
    layout->addWidget(label);
  };
  const auto addCode = [&](const QString &code, int lines) {
    auto *box = new QPlainTextEdit(code, &dialog);
    box->setReadOnly(true);
    box->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    box->setFixedHeight(box->fontMetrics().lineSpacing() * lines + 28);
    layout->addWidget(box);
    auto *copy = new QPushButton(tr("Copy"), &dialog);
    copy->setAutoDefault(false);
    layout->addWidget(copy, 0, Qt::AlignRight);
    connect(copy, &QPushButton::clicked, &dialog, [copy, code]() {
      QGuiApplication::clipboard()->setText(code);
      copy->setText(tr("Copied"));
    });
  };
  addText(tr("Assistants that speak the Model Context Protocol (MCP) can make "
             "and change drawings with this app. In Claude Code, run:"));
  addCode(command, 2);
  addText(tr("In other apps, add this to the list of MCP servers:"));
  addCode(config, 8);
  addText(tr("An assistant works on drawings of its own and saves them as "
             "files. To let it use the drawing in this window as well, turn "
             "on Help > Let AI Assistants Draw Here. You can undo what it "
             "does with Ctrl+Z."));
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog.resize(600, dialog.sizeHint().height());
  dialog.exec();
}
