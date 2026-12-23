/**
 * @file search_bar.h
 * @brief Floating search bar overlay for text search.
 */
#ifndef SEARCH_BAR_H
#define SEARCH_BAR_H

#include <QFrame>

class QLabel;
class QLineEdit;
class QPushButton;

/**
 * @brief Floating search bar widget for text search.
 *
 * Provides a compact search interface with text input, prev/next
 * navigation, match count display, and close button. Designed to
 * float over the top-right corner of its parent widget.
 */
class SearchBar : public QFrame {
  Q_OBJECT

public:
  explicit SearchBar(const QString &placeholder, QWidget *parent = nullptr);
  ~SearchBar() override = default;

  /**
   * @brief Show the search bar and focus the input field
   */
  void activate();

  /**
   * @brief Hide the search bar and clear search state
   */
  void deactivate();

  /**
   * @brief Update the match count display
   * @param current Current match index (1-based), 0 if no matches
   * @param total Total number of matches
   * @param searching Pages are still being searched (no verdict yet)
   */
  void setMatchInfo(int current, int total, bool searching = false);

  /**
   * @brief Get the current search text
   */
  QString searchText() const;

signals:
  /** @brief Emitted when the search text changes */
  void searchTextChanged(const QString &text);

  /** @brief Emitted when user clicks "Next" or presses Enter */
  void findNext();

  /** @brief Emitted when user clicks "Previous" or presses Shift+Enter */
  void findPrevious();

  /** @brief Emitted when the search bar is closed */
  void closed();

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;

private:
  QLineEdit *searchInput_;
  QPushButton *prevButton_;
  QPushButton *nextButton_;
  QLabel *matchLabel_;
  QPushButton *closeButton_;

public:
  /** @brief Keep the bar anchored top-right inside its parent. */
  void positionInParent();
};

#endif // SEARCH_BAR_H
