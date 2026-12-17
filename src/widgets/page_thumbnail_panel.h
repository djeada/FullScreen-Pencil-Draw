/**
 * @file page_thumbnail_panel.h
 * @brief Collapsible page thumbnail panel for PDF navigation.
 */
#ifndef PAGE_THUMBNAIL_PANEL_H
#define PAGE_THUMBNAIL_PANEL_H

#ifdef HAVE_QT_PDF

#include <QListWidget>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>
#include <QWidget>

class PdfViewer;
class QLabel;
class QTimer;

/**
 * @brief A collapsible panel showing page thumbnails for PDF navigation.
 *
 * Displays vertical thumbnails of PDF pages with page numbers.
 * Clicking a thumbnail navigates to that page.
 */
class PageThumbnailPanel : public QWidget {
  Q_OBJECT

public:
  explicit PageThumbnailPanel(PdfViewer *viewer, QWidget *parent = nullptr);
  ~PageThumbnailPanel() override;

  /**
   * @brief Toggle panel visibility
   */
  void toggleVisibility();

  /**
   * @brief Check if panel is visible
   * @return true if visible
   */
  bool isPanelVisible() const { return isVisible(); }

  /**
   * @brief Refresh all thumbnails
   */
  void refreshThumbnails();

  /**
   * @brief Update the current page selection
   * @param pageIndex The page to select (0-based)
   */
  void setCurrentPage(int pageIndex);

signals:
  /**
   * @brief Emitted when a page is selected
   * @param pageIndex The selected page (0-based)
   */
  void pageSelected(int pageIndex);

  /**
   * @brief Emitted when visibility changes
   * @param visible New visibility state
   */
  void visibilityChanged(bool visible);

private slots:
  void onItemClicked(QListWidgetItem *item);
  void onPdfLoaded();
  void onPdfClosed();
  void onPageChanged(int pageIndex, int pageCount);

private:
  PdfViewer *pdfViewer_;
  QLabel *header_;
  QListWidget *thumbnailList_;
  QVBoxLayout *layout_;
  // Thumbnails render one page per event-loop turn so opening a large PDF
  // (or toggling dark mode) never freezes the UI.
  QTimer *thumbnailTimer_ = nullptr;
  int nextThumbnail_ = 0;
  // Pages whose annotations changed, redrawn once the changes pause.
  QTimer *changedTimer_ = nullptr;
  QTimer *settledTimer_ = nullptr; ///< again, for text that renders late
  QSet<int> changedPages_;
  QSet<int> recentPages_;

  static constexpr int THUMBNAIL_WIDTH = 120;
  static constexpr int THUMBNAIL_HEIGHT = 160;

  void setupUI();
  void applyTheme();
  void generateThumbnails();
  QPixmap renderThumbnail(int pageIndex);
  void renderNextThumbnail();
  void markChanged(int pageIndex);
  void renderPages(const QSet<int> &pages);
};

#endif // HAVE_QT_PDF

#endif // PAGE_THUMBNAIL_PANEL_H
