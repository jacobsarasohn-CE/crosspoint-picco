#pragma once

#include <string>
#include <vector>

#include <FreeInkUI.h>

#include "activities/UiListActivity.h"

// The reading queue: articles the Instapaper plugin saved to its folder, the
// started ones first and then the unread, under a Sync row that fetches new
// ones and a Sort row that flips the unread between newest and oldest saved.
// Archived articles live in the Read folder; a row at the foot opens it.
// Opens without Wi-Fi. On a touch screen a Previous and a Next button under
// the list turn its pages, since a swipe from the bottom edge goes Home.
class ArticlesActivity final : public UiListActivity {
 public:
  // Folder name of the plugin whose catalog Sync downloads from.
  static constexpr const char* PLUGIN = "instapaper";
  // The plugin's download.dest_dir.
  static constexpr const char* DIR = "/Instapaper";
  // Written after each sync: {"ts": unix seconds, "more": books still to get}.
  static constexpr const char* SYNC_STATE = "/.crosspoint/articles_sync.json";
  // The chosen order of the unread: {"oldest": true|false}.
  static constexpr const char* SORT_STATE = "/.crosspoint/articles_sort.json";
  // The field of a listed article that holds when it was saved (unix seconds),
  // and the sidecar key Sync copies it to.
  static constexpr const char* SAVED_FIELD = "time";
  static constexpr const char* SAVED_KEY = "catalog_saved";
  // The sidecar key Sync copies the listed title to. The file name stands in
  // until a sync has recorded it.
  static constexpr const char* TITLE_KEY = "catalog_title";

  // True when the plugin is installed or its folder already holds articles.
  static bool available();
  // True for a book inside the article folder.
  static bool isArticle(const std::string& path);
  // Estimated minutes to read an article EPUB from the size of its text, 0
  // when it has no article body.
  static int readingMinutes(const std::string& bookPath);

  // The title to show for an article: the listed one, else its file name
  // without the extension.
  static std::string titleFor(const std::string& bookPath);
  // File names of the first articles in the list's order, the one at
  // currentPath left out. Reads every sidecar, so it takes a moment.
  static std::vector<std::string> upNext(const std::string& currentPath, size_t max);

  explicit ArticlesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;

 private:
  struct Article {
    std::string file;      // name inside DIR
    std::string title;     // file name without its extension
    std::string subtitle;  // "Author · 7 min"
    std::string progress;  // "40%", empty before the first page turn
    uint32_t saved = 0;     // when it was saved to Instapaper, 0 until a sync records it
    uint32_t modified = 0;  // the file's own date, the fallback order
    bool started = false;
  };

  // Enough for a long queue; each entry costs a few hundred bytes.
  static constexpr size_t MAX_ARTICLES = 200;

  std::vector<Article> articles;
  std::vector<freeink::ui::ListItem> rows;
  std::string syncSubtitle;
  bool oldestFirst = false;
  // The row a tap or a return from reading left selected. It is drawn plain;
  // the highlight is for a selection the buttons moved.
  int quietSelection = 0;

  // Rows: Sync, Sort, the articles, Archived, All files.
  static constexpr int FIRST_ARTICLE_ROW = 2;
  static constexpr int TRAILING_ROWS = 2;

  int listCount() const override { return static_cast<int>(rows.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override { return "Articles"; }
#if FREEINK_CAP_TOUCH
  bool canSwipeDelete(int index) const override { return index >= FIRST_ARTICLE_ROW && index < listCount() - TRAILING_ROWS; }
  void swipeDelete(int index) override;
  freeink::ui::BitmapRef swipeDeleteIcon() const override;
#endif

#if FREEINK_CAP_TOUCH
  static constexpr freeink::ui::ActionId ACTION_PAGE_PREVIOUS = ACTION_USER;
  static constexpr freeink::ui::ActionId ACTION_PAGE_NEXT = ACTION_USER + 1;
  // Height of the page buttons, and the air around them.
  static constexpr int16_t PAGER_HEIGHT = 52;
  static constexpr int16_t PAGER_GAP = 8;
  static constexpr int16_t PAGER_BUTTON_WIDTH = 132;
  // Holds a 324-byte StyleSet, so it stays off the render task's stack.
  freeink::ui::ButtonProps pagerButton;
  static void onPageEvent(const freeink::ui::ActionEvent& event, void* user);
#endif

  // Every article in the folder with its file date and reading progress.
  static std::vector<Article> scan();
  static void sortQueue(std::vector<Article>& articles, bool oldestFirst);
  // The order the Sort row was left on.
  static bool savedOldestFirst();
  void loadArticles();
  void sortArticles();
  void toggleSort();
  void buildRows();
  std::string articlePath(size_t i) const { return std::string(DIR) + "/" + articles[i].file; }
};
