/**
 * @file command_palette.h
 * @brief Find any command by typing part of its name (Ctrl+K).
 */
#ifndef COMMAND_PALETTE_H
#define COMMAND_PALETTE_H

#include <QDialog>
#include <QKeySequence>
#include <QList>
#include <QString>
#include <functional>

class QLineEdit;
class QListWidget;

struct PaletteCommand {
  QString name;
  QString where;    ///< the menu it is in, or a word such as "Tool"
  QString shortcut; ///< as shown
  std::function<void()> run;
  QString alsoCalled = QString(); ///< searched like the name, not shown
};

class CommandPalette : public QDialog {
  Q_OBJECT

public:
  /// @p commands in the order to show them while nothing is typed.
  explicit CommandPalette(QList<PaletteCommand> commands,
                          QWidget *parent = nullptr);

  /// How well @p command fits the typed words; 0: not at all.
  static int score(const PaletteCommand &command, const QString &typed);

  /// The command that was chosen, to be run once the palette is gone.
  std::function<void()> chosen() const { return chosen_; }
  QString chosenName() const { return chosenName_; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void refill(const QString &typed);
  void choose();

  QList<PaletteCommand> commands_;
  QLineEdit *input_;
  QListWidget *list_;
  std::function<void()> chosen_;
  QString chosenName_;
};

#endif // COMMAND_PALETTE_H
