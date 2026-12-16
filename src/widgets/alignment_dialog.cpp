/**
 * @file alignment_dialog.cpp
 * @brief Implementation of the AlignmentDialog.
 */
#include "alignment_dialog.h"
#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

AlignmentDialog::AlignmentDialog(int selectedCount, QWidget *parent)
    : QDialog(parent) {
  setWindowTitle("Align Items");
  setModal(true);
  setMinimumWidth(340);

  QVBoxLayout *mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(24, 24, 24, 24);
  mainLayout->setSpacing(18);

  auto *buttons = new QButtonGroup(this);
  QGroupBox *places = new QGroupBox("Position", this);
  auto *grid = new QGridLayout(places);
  const QList<QPair<QString, AlignmentMode>> choices{
      {"Left edges", AlignmentMode::Left},
      {"Centres (column)", AlignmentMode::Center},
      {"Right edges", AlignmentMode::Right},
      {"Top edges", AlignmentMode::Top},
      {"Middles (row)", AlignmentMode::Middle},
      {"Bottom edges", AlignmentMode::Bottom},
      {"Space evenly across", AlignmentMode::DistributeAcross},
      {"Space evenly down", AlignmentMode::DistributeDown}};
  for (int i = 0; i < choices.size(); ++i) {
    auto *radio = new QRadioButton(choices.at(i).first, places);
    const bool spacing = i >= 6;
    radio->setEnabled(selectedCount >= (spacing ? 3 : 2));
    grid->addWidget(radio, spacing ? 3 : i % 3, spacing ? i - 6 : i / 3);
    buttons->addButton(radio);
    positions_.append({radio, choices.at(i).second});
  }
  mainLayout->addWidget(places);

  QGroupBox *group = new QGroupBox("Rotation", this);
  QVBoxLayout *groupLayout = new QVBoxLayout(group);
  groupLayout->setSpacing(12);

  alignToAxesRadio_ =
      new QRadioButton("Align with axes (reset rotation to 0°)", group);
  alignToAxesRadio_->setChecked(true);
  groupLayout->addWidget(alignToAxesRadio_);

  alignParallelRadio_ = new QRadioButton(
      "Make parallel (match rotation of the first selected item)", group);
  groupLayout->addWidget(alignParallelRadio_);

  alignPerpendicularRadio_ = new QRadioButton(
      "Make perpendicular (90° from the first selected item)", group);
  groupLayout->addWidget(alignPerpendicularRadio_);
  buttons->addButton(alignToAxesRadio_);
  buttons->addButton(alignParallelRadio_);
  buttons->addButton(alignPerpendicularRadio_);

  // Disable multi-item options when fewer than 2 items are selected
  bool multiItem = selectedCount >= 2;
  alignParallelRadio_->setEnabled(multiItem);
  alignPerpendicularRadio_->setEnabled(multiItem);

  if (!multiItem) {
    alignParallelRadio_->setToolTip("Select two or more items to enable");
    alignPerpendicularRadio_->setToolTip("Select two or more items to enable");
  }

  mainLayout->addWidget(group);
  mainLayout->addSpacing(10);

  QDialogButtonBox *buttonBox = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttonBox->button(QDialogButtonBox::Ok)->setMinimumHeight(40);
  buttonBox->button(QDialogButtonBox::Cancel)->setMinimumHeight(40);
  mainLayout->addWidget(buttonBox);

  connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

AlignmentMode AlignmentDialog::alignmentMode() const {
  for (const auto &[radio, mode] : positions_)
    if (radio->isChecked())
      return mode;
  if (alignParallelRadio_->isChecked())
    return AlignmentMode::AlignParallel;
  if (alignPerpendicularRadio_->isChecked())
    return AlignmentMode::AlignPerpendicular;
  return AlignmentMode::AlignToAxes;
}
