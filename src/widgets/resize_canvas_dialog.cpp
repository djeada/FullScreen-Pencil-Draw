// resize_canvas_dialog.cpp
#include "resize_canvas_dialog.h"
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QVBoxLayout>

ResizeCanvasDialog::ResizeCanvasDialog(int currentWidth, int currentHeight,
                                       QWidget *parent)
    : QDialog(parent), selectedAnchor_(Center) {

  setWindowTitle("Resize Canvas");
  setModal(true);
  setMinimumWidth(340);

  currentSizeLabel_ = new QLabel(QString("Current size: %1 \u00d7 %2 px")
                                     .arg(currentWidth)
                                     .arg(currentHeight),
                                 this);
  currentSizeLabel_->setStyleSheet(
      "QLabel { font-size: 12px; padding: 6px 0; font-weight: 500; }");

  widthSpinBox_ = new QSpinBox(this);
  widthSpinBox_->setRange(1, 16384);
  widthSpinBox_->setValue(currentWidth);
  widthSpinBox_->setSuffix(" px");
  widthSpinBox_->setMinimumHeight(40);

  heightSpinBox_ = new QSpinBox(this);
  heightSpinBox_->setRange(1, 16384);
  heightSpinBox_->setValue(currentHeight);
  heightSpinBox_->setSuffix(" px");
  heightSpinBox_->setMinimumHeight(40);

  QVBoxLayout *mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(24, 24, 24, 24);
  mainLayout->setSpacing(18);

  mainLayout->addWidget(currentSizeLabel_);

  QFormLayout *formLayout = new QFormLayout();
  formLayout->setSpacing(14);
  formLayout->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  formLayout->addRow("Width:", widthSpinBox_);
  formLayout->addRow("Height:", heightSpinBox_);
  mainLayout->addLayout(formLayout);

  // Anchor position selector
  QGroupBox *anchorGroup = new QGroupBox("Anchor", this);
  QGridLayout *anchorLayout = new QGridLayout(anchorGroup);
  anchorLayout->setSpacing(4);

  // Grid order matches the Anchor enum.
  const struct {
    QString name;
    QString toolTip;
  } anchors[] = {
      {tr("Top left"), tr("Keep the top left corner fixed")},
      {tr("Top center"), tr("Keep the midpoint of the top edge fixed")},
      {tr("Top right"), tr("Keep the top right corner fixed")},
      {tr("Middle left"), tr("Keep the midpoint of the left edge fixed")},
      {tr("Center"), tr("Keep the center fixed")},
      {tr("Middle right"), tr("Keep the midpoint of the right edge fixed")},
      {tr("Bottom left"), tr("Keep the bottom left corner fixed")},
      {tr("Bottom center"), tr("Keep the midpoint of the bottom edge fixed")},
      {tr("Bottom right"), tr("Keep the bottom right corner fixed")},
  };
  for (int i = 0; i < 9; ++i) {
    anchorButtons_[i] = new QPushButton(this);
    anchorButtons_[i]->setFixedSize(28, 28);
    anchorButtons_[i]->setCheckable(true);
    anchorButtons_[i]->setAccessibleName(anchors[i].name);
    anchorButtons_[i]->setToolTip(anchors[i].toolTip);
    anchorButtons_[i]->setProperty("anchorIndex", i);
    connect(anchorButtons_[i], &QPushButton::clicked, this,
            &ResizeCanvasDialog::onAnchorClicked);
    anchorLayout->addWidget(anchorButtons_[i], i / 3, i % 3);
  }

  updateAnchorButtons();
  mainLayout->addWidget(anchorGroup);

  mainLayout->addSpacing(10);

  QDialogButtonBox *buttonBox = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttonBox->button(QDialogButtonBox::Ok)->setMinimumHeight(40);
  buttonBox->button(QDialogButtonBox::Cancel)->setMinimumHeight(40);
  // The OK button follows the app theme (accent, light/dark) like every
  // other dialog; a hardcoded style clashed with both themes.
  buttonBox->button(QDialogButtonBox::Ok)->setDefault(true);
  mainLayout->addWidget(buttonBox);

  connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

  setLayout(mainLayout);
}

int ResizeCanvasDialog::getWidth() const { return widthSpinBox_->value(); }

int ResizeCanvasDialog::getHeight() const { return heightSpinBox_->value(); }

ResizeCanvasDialog::Anchor ResizeCanvasDialog::getAnchor() const {
  return selectedAnchor_;
}

void ResizeCanvasDialog::onAnchorClicked() {
  QPushButton *btn = qobject_cast<QPushButton *>(sender());
  if (!btn)
    return;
  selectedAnchor_ = static_cast<Anchor>(btn->property("anchorIndex").toInt());
  updateAnchorButtons();
}

void ResizeCanvasDialog::updateAnchorButtons() {
  for (int i = 0; i < 9; ++i) {
    anchorButtons_[i]->setChecked(i == static_cast<int>(selectedAnchor_));
  }
}
