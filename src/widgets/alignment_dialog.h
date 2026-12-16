/**
 * @file alignment_dialog.h
 * @brief Dialog for alignment operations on selected items.
 *
 * Provides options to:
 * - Align items to the canvas axes (reset rotation to 0°)
 * - Align two or more items to be parallel (match rotation)
 * - Align two or more items to be perpendicular (90° offset)
 */
#ifndef ALIGNMENT_DIALOG_H
#define ALIGNMENT_DIALOG_H

#include <QDialog>
#include <QList>
#include <QPair>
#include <QRadioButton>

/**
 * @brief Alignment mode enum
 */
enum class AlignmentMode {
  AlignToAxes,        ///< Reset rotation to 0° (align with canvas axes)
  AlignParallel,      ///< Make all selected items share the same rotation
  AlignPerpendicular, ///< Rotate items to be perpendicular to the first
                      ///< selected
  Left,               ///< Line up left edges
  Center,             ///< Line up centres in a column
  Right,              ///< Line up right edges
  Top,                ///< Line up top edges
  Middle,             ///< Line up centres in a row
  Bottom,             ///< Line up bottom edges
  DistributeAcross,   ///< Equal gaps from left to right
  DistributeDown      ///< Equal gaps from top to bottom
};

class AlignmentDialog : public QDialog {
  Q_OBJECT

public:
  explicit AlignmentDialog(int selectedCount, QWidget *parent = nullptr);

  /**
   * @brief Get the selected alignment mode
   */
  AlignmentMode alignmentMode() const;

private:
  QRadioButton *alignToAxesRadio_;
  QRadioButton *alignParallelRadio_;
  QRadioButton *alignPerpendicularRadio_;
  QList<QPair<QRadioButton *, AlignmentMode>> positions_;
};

#endif // ALIGNMENT_DIALOG_H
