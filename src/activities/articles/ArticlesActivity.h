#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"

// The reading queue: articles the Instapaper plugin saved to its folder,
// newest first, under a Sync row that fetches new ones. Opens without Wi-Fi.
class ArticlesActivity final : public UiListActivity {
 public:
  // Folder name of the plugin whose catalog Sync downloads from.
  static constexpr const char* PLUGIN = "instapaper";
  // The plugin's download.dest_dir.
  static constexpr const char* DIR = "/Instapaper";

  // True when the plugin is installed or its folder already holds articles.
  static bool available();

  explicit ArticlesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 private:
  struct Article {
    std::string file;      // name inside DIR
    std::string title;     // file name without its extension
    std::string author;    // from the book sidecar, may be empty
    std::string progress;  // "40%", empty before the first page turn
    uint32_t modified = 0;
  };

  // Enough for a long queue; each entry costs a few hundred bytes.
  static constexpr size_t MAX_ARTICLES = 200;

  std::vector<Article> articles;
  std::vector<freeink::ui::ListItem> rows;
  std::string syncSubtitle;

  int listCount() const override { return static_cast<int>(rows.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override { return "Articles"; }

  void loadArticles();
};
