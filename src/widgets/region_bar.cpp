/**
 * @file region_bar.cpp
 * @brief The small toolbar that appears under a selected area.
 */
#include "region_bar.h"
#include <QHBoxLayout>
#include <QToolButton>

RegionBar::RegionBar(QWidget *parent) : QFrame(parent) {
  setObjectName("regionBar");
  setCursor(Qt::ArrowCursor);
  setStyleSheet(
      "QFrame#regionBar { background: #17212b; border: 1px solid #f97316;"
      "  border-radius: 8px; }"
      "QToolButton { color: #fff7ed; background: transparent; border: none;"
      "  border-radius: 6px; padding: 6px 10px; font-weight: 600; }"
      "QToolButton:hover { background: #f97316; color: #fffaf4; }");

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  layout->setSpacing(2);

  const struct {
    Command command;
    const char *text;
    const char *tip;
  } buttons[] = {
      {Command::CutOut, "Cut out",
       "Lift this part into its own object (or just drag it)"},
      {Command::Copy, "Copy", "Copy as a picture (Ctrl+C)"},
      {Command::Duplicate, "Duplicate",
       "A copy of this part as a new object (Ctrl+D)"},
      {Command::Erase, "Erase", "Make this part transparent (Delete)"},
      {Command::Crop, "Crop", "Keep only this area (Enter)"},
      {Command::Pixelate, "Pixelate", "Hide details with coarse blocks"},
      {Command::Blur, "Blur", "Blur this part of the image"},
      {Command::Cancel, "\u2715", "Drop the selection (Esc)"},
  };
  for (const auto &entry : buttons) {
    auto *button = new QToolButton(this);
    button->setText(QString::fromUtf8(entry.text));
    button->setToolTip(tr(entry.tip));
    button->setFocusPolicy(Qt::NoFocus);
    const Command command = entry.command;
    connect(button, &QToolButton::clicked, this,
            [this, command]() { emit triggered(command); });
    layout->addWidget(button);
  }
  hide();
}

void RegionBar::showBeside(const QRect &area) {
  adjustSize();
  const QSize bounds = parentWidget() ? parentWidget()->size() : size();
  int x = area.right() - width();
  int y = area.bottom() + 8;
  if (y + height() > bounds.height())
    y = area.top() - height() - 8; // no room below: go above
  x = qBound(4, x, qMax(4, bounds.width() - width() - 4));
  y = qBound(4, y, qMax(4, bounds.height() - height() - 4));
  move(x, y);
  show();
  raise();
}
