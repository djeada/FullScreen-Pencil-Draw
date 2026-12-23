/**
 * @file command_palette.cpp
 */
#include "command_palette.h"
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <algorithm>

namespace {
constexpr int kWhereRole = Qt::UserRole + 1;
constexpr int kShortcutRole = Qt::UserRole + 2;
constexpr int kIndexRole = Qt::UserRole + 3;

/// Name on the left with its menu in grey, shortcut on the right.
class CommandDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    QStyleOptionViewItem row = option;
    initStyleOption(&row, index);
    const QString name = row.text;
    row.text.clear();
    row.widget->style()->drawControl(QStyle::CE_ItemViewItem, &row, painter,
                                     row.widget);
    const bool active = row.state & QStyle::State_Selected;
    const QColor text =
        row.palette.color(active ? QPalette::HighlightedText : QPalette::Text);
    QColor quiet = text;
    quiet.setAlphaF(active ? 0.8 : 0.55);
    QRect room = row.rect.adjusted(10, 0, -10, 0);
    painter->save();
    painter->setFont(row.font);
    const QString shortcut = index.data(kShortcutRole).toString();
    painter->setPen(quiet);
    painter->drawText(room, Qt::AlignVCenter | Qt::AlignRight, shortcut);
    room.setRight(room.right() - row.fontMetrics.horizontalAdvance(shortcut) -
                  16);
    painter->setPen(text);
    const QString shown =
        row.fontMetrics.elidedText(name, Qt::ElideRight, room.width());
    painter->drawText(room, Qt::AlignVCenter | Qt::AlignLeft, shown);
    room.setLeft(room.left() + row.fontMetrics.horizontalAdvance(shown) + 12);
    painter->setPen(quiet);
    painter->drawText(
        room, Qt::AlignVCenter | Qt::AlignLeft,
        row.fontMetrics.elidedText(index.data(kWhereRole).toString(),
                                   Qt::ElideRight, qMax(0, room.width())));
    painter->restore();
  }
  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &) const override {
    return QSize(100, option.fontMetrics.height() + 14);
  }
};
} // namespace

CommandPalette::CommandPalette(QList<PaletteCommand> commands, QWidget *parent)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint),
      commands_(std::move(commands)) {
  setObjectName("commandPalette");
  input_ = new QLineEdit(this);
  input_->setPlaceholderText(tr("What do you want to do?"));
  input_->installEventFilter(this);
  list_ = new QListWidget(this);
  list_->setItemDelegate(new CommandDelegate(list_));
  list_->setFocusPolicy(Qt::NoFocus); // typing goes on in the field
  list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list_->setUniformItemSizes(true);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->addWidget(input_);
  layout->addWidget(list_);
  resize(560, 420);
  if (parent) {
    const QPoint top = parent->mapToGlobal(
        QPoint((parent->width() - width()) / 2, parent->height() / 8));
    move(top);
  }
  connect(input_, &QLineEdit::textChanged, this, &CommandPalette::refill);
  connect(input_, &QLineEdit::returnPressed, this, &CommandPalette::choose);
  connect(list_, &QListWidget::itemClicked, this, &CommandPalette::choose);
  refill(QString());
  input_->setFocus();
}

int CommandPalette::score(const PaletteCommand &command, const QString &typed) {
  // Every word typed has to begin a word of the command, in any order; the
  // menu's name counts too, but less.
  const QStringList names =
      (command.name + QLatin1Char(' ') + command.alsoCalled)
          .toLower()
          .split(QLatin1Char(' '), Qt::SkipEmptyParts);
  const QStringList places =
      command.where.toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  int total = 1;
  const QStringList words =
      typed.toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  for (const QString &word : words) {
    int best = 0;
    for (int i = 0; i < names.size(); ++i) {
      if (names.at(i) == word)
        best = qMax(best, 12);
      else if (names.at(i).startsWith(word))
        best = qMax(best, 10);
      else if (word.size() > 2 && names.at(i).contains(word))
        best = qMax(best, 4);
      if (best >= 10 && i == 0)
        best += 3; // it starts the name
    }
    for (const QString &place : places)
      if (place.startsWith(word))
        best = qMax(best, 2);
    if (best == 0)
      return 0;
    total += best;
  }
  return total;
}

void CommandPalette::refill(const QString &typed) {
  QList<QPair<int, int>> ranked; // score, index
  for (int i = 0; i < commands_.size(); ++i)
    if (const int fit = score(commands_.at(i), typed))
      ranked.append({fit, i});
  std::stable_sort(
      ranked.begin(), ranked.end(),
      [](const auto &a, const auto &b) { return a.first > b.first; });
  list_->clear();
  for (const auto &[fit, index] : std::as_const(ranked)) {
    const PaletteCommand &command = commands_.at(index);
    auto *item = new QListWidgetItem(command.name, list_);
    item->setData(kWhereRole, command.where);
    item->setData(kShortcutRole, command.shortcut);
    item->setData(kIndexRole, index);
  }
  if (ranked.isEmpty()) {
    auto *none = new QListWidgetItem(tr("Nothing by that name"), list_);
    none->setFlags(Qt::NoItemFlags);
  } else {
    list_->setCurrentRow(0);
  }
}

void CommandPalette::choose() {
  const QListWidgetItem *item = list_->currentItem();
  if (!item || !item->data(kIndexRole).isValid())
    return;
  const PaletteCommand &command = commands_.at(item->data(kIndexRole).toInt());
  chosen_ = command.run;
  chosenName_ = command.name;
  accept();
}

bool CommandPalette::eventFilter(QObject *watched, QEvent *event) {
  if (watched == input_ && event->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent *>(event)->key();
    const int page = 8;
    const int step = key == Qt::Key_Down       ? 1
                     : key == Qt::Key_Up       ? -1
                     : key == Qt::Key_PageDown ? page
                     : key == Qt::Key_PageUp   ? -page
                                               : 0;
    if (step != 0 && list_->count() > 0) {
      const int count = list_->count();
      const int row = list_->currentRow() + step;
      // Single steps go round at the ends.
      list_->setCurrentRow(qAbs(step) == 1 ? (row + count) % count
                                           : qBound(0, row, count - 1));
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}
