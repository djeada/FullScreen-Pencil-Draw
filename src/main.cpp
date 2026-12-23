#include "core/app_constants.h"
#include "core/theme_manager.h"
#include "mcp/assistant_host.h"
#include "windows/main_window.h"
#include <QApplication>
#include <QStringList>
#include <cstdio>
#include <cstring>

namespace {

constexpr char kHelp[] =
    "Usage: FullScreen-Pencil-Draw [file]\n"
    "       FullScreen-Pencil-Draw --mcp\n"
    "\n"
    "  file       A project (.fspd), picture or PDF to open.\n"
    "  --mcp      Let an AI assistant draw: serve the Model Context Protocol\n"
    "             on standard input and output, without a window.\n"
    "             See docs/MCP.md.\n"
    "  --help     Show this text.\n"
    "  --version  Show the version.\n";

bool has(int argc, char *argv[], const char *option) {
  for (int i = 1; i < argc; ++i)
    if (std::strcmp(argv[i], option) == 0)
      return true;
  return false;
}

} // namespace

int main(int argc, char *argv[]) {
  if (has(argc, argv, "--help")) {
    std::fputs(kHelp, stdout);
    return 0;
  }
  if (has(argc, argv, "--version")) {
    std::puts("FullScreen Pencil Draw 0.1");
    return 0;
  }
  const bool mcp = has(argc, argv, "--mcp");
  if (mcp) {
    // Nothing is shown, so no display is needed (or a place in the Dock).
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
      qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
    qputenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1");
  }
  QApplication app(argc, argv);

  // Set application info for QSettings
  app.setOrganizationName(AppConstants::OrganizationName);
  app.setApplicationName(AppConstants::ApplicationName);

  if (mcp) {
    app.setQuitOnLastWindowClosed(false);
    return runMcpServer();
  }

  // Initialize theme manager (loads saved preference)
  ThemeManager::instance();

  MainWindow window;
  window.showAtStartup(); // full screen unless the user left it (F11)

  // `FullScreen-Pencil-Draw file.fspd` (or a file manager's "Open with").
  const QStringList args = app.arguments();
  if (args.size() > 1)
    window.openPath(args.at(1));
  return app.exec();
}
