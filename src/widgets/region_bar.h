/**
 * @file region_bar.h
 * @brief The small toolbar that appears under a selected area.
 */
#ifndef REGION_BAR_H
#define REGION_BAR_H

#include <QFrame>

class RegionBar : public QFrame {
  Q_OBJECT

public:
  enum class Command {
    CutOut,
    Copy,
    Duplicate,
    Erase,
    Crop,
    Pixelate,
    Blur,
    Cancel
  };
  Q_ENUM(Command)

  explicit RegionBar(QWidget *parent = nullptr);

  /// Show next to @p area (parent coordinates), kept inside the parent.
  void showBeside(const QRect &area);

signals:
  void triggered(RegionBar::Command command);
};

#endif // REGION_BAR_H
