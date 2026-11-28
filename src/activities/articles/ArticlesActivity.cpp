#include "ArticlesActivity.h"

#include <ArduinoJson.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "util/BookProgress.h"

namespace fui = freeink::ui;

namespace {
constexpr size_t NAME_BUFFER_SIZE = 256;
constexpr size_t SIDECAR_CAP = 2 * 1024;

// The author the catalog download stored beside the book, or "".
std::string sidecarAuthor(const std::string& bookPath) {
  std::string raw;
  if (!Storage.readFileToString("ART", bookPath + ".meta.json", SIDECAR_CAP, raw)) return {};
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok) return {};
  const char* author = doc["catalog_author"] | "";
  return author;
}
}  // namespace

bool ArticlesActivity::available() {
  return Storage.exists(DIR) || Storage.exists("/.crosspoint/plugins/instapaper/device.json");
}

ArticlesActivity::ArticlesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("Articles", renderer, mappedInput) {}

void ArticlesActivity::loadArticles() {
  articles.clear();
  auto root = Storage.open(DIR);
  if (!root || !root.isDirectory()) return;

  char name[NAME_BUFFER_SIZE];
  root.rewindDirectory();
  for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(name, sizeof(name));
    if (name[0] == '.' || !FsHelpers::hasReflowableBookExtension(name)) continue;
    Article article;
    article.file = name;
    article.modified = file.modificationTime();
    articles.push_back(std::move(article));
  }
  root.close();

  // Newest first: the order they were saved to the reader.
  std::sort(articles.begin(), articles.end(), [](const Article& a, const Article& b) {
    return a.modified != b.modified ? a.modified > b.modified : FsHelpers::naturalLess(a.file, b.file);
  });
  if (articles.size() > MAX_ARTICLES) articles.resize(MAX_ARTICLES);

  for (auto& article : articles) {
    const std::string path = std::string(DIR) + "/" + article.file;
    const size_t dot = article.file.rfind('.');
    article.title = dot == std::string::npos ? article.file : article.file.substr(0, dot);
    article.author = sidecarAuthor(path);
    const int percent = loadBookProgress(path);
    if (percent > 0) {
      char buf[8];
      snprintf(buf, sizeof(buf), "%d%%", percent > 100 ? 100 : percent);
      article.progress = buf;
    }
  }
}

void ArticlesActivity::onEnter() {
  UiListActivity::onEnter();
  // Reading each sidecar and progress file takes a moment on a long queue.
  {
    RenderLock lock;
    GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  }
  loadArticles();

  char buf[48];
  if (articles.empty()) {
    snprintf(buf, sizeof(buf), "Get your saved articles");
  } else {
    snprintf(buf, sizeof(buf), "%u on this reader", static_cast<unsigned>(articles.size()));
  }
  syncSubtitle = buf;

  // Row 0 syncs, the last row opens the file browser, articles sit between.
  rows.assign(articles.size() + 2, fui::ListItem{});
  rows.front().label = "Sync";
  rows.front().subtitle = syncSubtitle.c_str();
  rows.front().bold = true;
  for (size_t i = 0; i < articles.size(); ++i) {
    auto& row = rows[i + 1];
    row.label = articles[i].title.c_str();
    if (!articles[i].author.empty()) row.subtitle = articles[i].author.c_str();
    if (!articles[i].progress.empty()) row.value = articles[i].progress.c_str();
  }
  rows.back().label = "All files";
  for (size_t i = 0; i < rows.size(); ++i) rows[i].actionValue = static_cast<int16_t>(i);
  requestUpdate();
}

void ArticlesActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rows.data();
  props.count = static_cast<uint16_t>(rows.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 1;
  syncListViewport(screen, props);
  screen.list(props);
}

void ArticlesActivity::activateIndex(const int index) {
  if (index < 0 || index >= listCount()) return;
  app.clearTapFlash();  // every row leaves this screen
  if (index == 0) {
    activityManager.goToArticleSync();
  } else if (index == listCount() - 1) {
    activityManager.goToFileBrowser("/");
  } else {
    activityManager.goToReader(std::string(DIR) + "/" + articles[index - 1].file);
  }
}

void ArticlesActivity::onBackButton() { onGoHome(HomeMenuItem::FILE_BROWSER); }
