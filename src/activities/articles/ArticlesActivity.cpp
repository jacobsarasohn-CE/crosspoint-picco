#include "ArticlesActivity.h"

#include <ArduinoJson.h>
#include <FreeInkUIIcon.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <ZipFile.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/reader/ReadFolder.h"
#include "components/UITheme.h"
#include "components/icons/archive24.h"
#include "components/icons/listIcons.h"
#include "components/icons/sort24.h"
#include "util/BookProgress.h"
#include "util/PluginEvents.h"

namespace fui = freeink::ui;

namespace {
constexpr size_t NAME_BUFFER_SIZE = 256;
constexpr size_t SIDECAR_CAP = 2 * 1024;
// The article body inside the EPUBs the converter builds.
constexpr const char* ARTICLE_ENTRY = "OEBPS/article.xhtml";
// Markup included, measured on converter output: about 6.5 bytes a word.
constexpr size_t BYTES_PER_MINUTE = 1500;  // 230 words a minute
// A clock that was never set reads 1970.
constexpr time_t CLOCK_SET_AFTER = 1700000000;

// The row the list was left on, so coming back from an article lands beside it.
int rememberedSelection = 0;

// "Nov 27", or "Nov 2025" for a date in another year than this one.
std::string shortDate(const time_t when) {
  static constexpr const char* MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  struct tm local {};
  localtime_r(&when, &local);
  const time_t now = time(nullptr);
  struct tm today {};
  localtime_r(&now, &today);
  char buf[16];
  if (now > CLOCK_SET_AFTER && today.tm_year != local.tm_year) {
    snprintf(buf, sizeof(buf), "%s %d", MONTHS[local.tm_mon % 12], local.tm_year + 1900);
  } else {
    snprintf(buf, sizeof(buf), "%s %d", MONTHS[local.tm_mon % 12], local.tm_mday);
  }
  return buf;
}

// "Author · 7 min · Nov 27" from the book sidecar, and the time the article
// was saved.
// The minutes are measured once and stored there, so later visits read one
// small file per article.
std::string articleSubtitle(const std::string& bookPath, uint32_t& saved, std::string& title) {
  const std::string sidecarPath = bookPath + ".meta.json";
  std::string raw;
  JsonDocument doc;
  const bool haveSidecar = Storage.readFileToString("ART", sidecarPath, SIDECAR_CAP, raw) &&
                           deserializeJson(doc, raw) == DeserializationError::Ok && doc.is<JsonObject>();
  std::string subtitle = haveSidecar ? std::string(doc["catalog_author"] | "") : std::string();
  int minutes = haveSidecar ? (doc["catalog_minutes"] | 0) : 0;
  saved = haveSidecar ? (doc[ArticlesActivity::SAVED_KEY] | 0U) : 0U;
  if (haveSidecar) {
    if (const char* listed = doc[ArticlesActivity::TITLE_KEY] | ""; listed[0] != '\0') title = listed;
  }
  if (minutes <= 0) {
    minutes = ArticlesActivity::readingMinutes(bookPath);
    if (minutes > 0 && haveSidecar) {
      doc["catalog_minutes"] = minutes;
      String out;
      serializeJson(doc, out);
      if (!Storage.writeFile(sidecarPath.c_str(), out)) LOG_ERR("ART", "Sidecar write failed: %s", sidecarPath.c_str());
    }
  }
  if (minutes > 0) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d min", minutes);
    if (!subtitle.empty()) subtitle += " \xC2\xB7 ";  // middle dot
    subtitle += buf;
  }
  if (saved > CLOCK_SET_AFTER) {
    if (!subtitle.empty()) subtitle += " \xC2\xB7 ";
    subtitle += shortDate(static_cast<time_t>(saved));
  }
  return subtitle;
}

// "Synced Nov 27, 7:40 PM · 45 more to get", from the last sync's state file.
std::string syncStatus(const size_t onReader) {
  std::string raw;
  JsonDocument doc;
  if (!Storage.readFileToString("ART", ArticlesActivity::SYNC_STATE, 256, raw) ||
      deserializeJson(doc, raw) != DeserializationError::Ok) {
    return onReader == 0 ? "Get your saved articles" : "Get new articles";
  }
  std::string status = "Synced";
  const time_t ts = static_cast<time_t>(doc["ts"] | 0LL);
  if (ts > CLOCK_SET_AFTER) {
    struct tm local {};
    localtime_r(&ts, &local);
    char when[24];
    snprintf(when, sizeof(when), ", %d:%02d %s", local.tm_hour % 12 == 0 ? 12 : local.tm_hour % 12, local.tm_min,
             local.tm_hour < 12 ? "AM" : "PM");
    status += " " + shortDate(ts) + when;
  }
  const int more = doc["more"] | 0;
  if (more > 0) {
    char buf[32];
    snprintf(buf, sizeof(buf), " \xC2\xB7 %d more to get", more);
    status += buf;
  }
  return status;
}
}  // namespace

bool ArticlesActivity::available() {
  return Storage.exists(DIR) || Storage.exists("/.crosspoint/plugins/instapaper/device.json");
}

bool ArticlesActivity::isArticle(const std::string& path) {
  const size_t n = strlen(DIR);
  return path.size() > n + 1 && path.compare(0, n, DIR) == 0 && path[n] == '/';
}

int ArticlesActivity::readingMinutes(const std::string& bookPath) {
  ZipFile zip(bookPath);
  size_t bytes = 0;
  if (!zip.getInflatedFileSize(ARTICLE_ENTRY, &bytes) || bytes == 0) return 0;
  const size_t minutes = (bytes + BYTES_PER_MINUTE / 2) / BYTES_PER_MINUTE;
  return minutes == 0 ? 1 : static_cast<int>(minutes);
}

ArticlesActivity::ArticlesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("Articles", renderer, mappedInput) {}

std::vector<ArticlesActivity::Article> ArticlesActivity::scan() {
  std::vector<Article> articles;
  auto root = Storage.open(DIR);
  if (!root || !root.isDirectory()) return articles;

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

  for (auto& article : articles) {
    const int percent = loadBookProgress(std::string(DIR) + "/" + article.file);
    article.started = percent > 0;
    if (article.started) {
      char buf[8];
      snprintf(buf, sizeof(buf), "%d%%", percent > 100 ? 100 : percent);
      article.progress = buf;
    }
  }
  return articles;
}

std::string ArticlesActivity::titleFor(const std::string& bookPath) {
  std::string raw;
  JsonDocument doc;
  if (Storage.readFileToString("ART", bookPath + ".meta.json", SIDECAR_CAP, raw) &&
      deserializeJson(doc, raw) == DeserializationError::Ok) {
    if (const char* listed = doc[TITLE_KEY] | ""; listed[0] != '\0') return listed;
  }
  const size_t slash = bookPath.rfind('/');
  const std::string file = slash == std::string::npos ? bookPath : bookPath.substr(slash + 1);
  const size_t dot = file.rfind('.');
  return dot == std::string::npos ? file : file.substr(0, dot);
}

bool ArticlesActivity::savedOldestFirst() {
  std::string raw;
  JsonDocument doc;
  return Storage.readFileToString("ART", SORT_STATE, 64, raw) && deserializeJson(doc, raw) == DeserializationError::Ok &&
         (doc["oldest"] | false);
}

std::vector<std::string> ArticlesActivity::upNext(const std::string& currentPath, const size_t max) {
  std::vector<Article> queue = scan();
  for (auto& article : queue) {
    std::string raw;
    JsonDocument doc;
    if (Storage.readFileToString("ART", std::string(DIR) + "/" + article.file + ".meta.json", SIDECAR_CAP, raw) &&
        deserializeJson(doc, raw) == DeserializationError::Ok) {
      article.saved = doc[SAVED_KEY] | 0U;
    }
  }
  sortQueue(queue, savedOldestFirst());
  std::vector<std::string> names;
  for (const auto& article : queue) {
    if (names.size() >= max) break;
    if (std::string(DIR) + "/" + article.file != currentPath) names.push_back(article.file);
  }
  return names;
}

void ArticlesActivity::loadArticles() {
  articles = scan();
  for (auto& article : articles) {
    const size_t dot = article.file.rfind('.');
    article.title = dot == std::string::npos ? article.file : article.file.substr(0, dot);
    article.subtitle = articleSubtitle(std::string(DIR) + "/" + article.file, article.saved, article.title);
  }
  // A queue past the cap keeps its newest.
  if (articles.size() > MAX_ARTICLES) {
    sortQueue(articles, false);
    articles.resize(MAX_ARTICLES);
  }
  sortArticles();
}

void ArticlesActivity::sortArticles() { sortQueue(articles, oldestFirst); }

// Started articles first, newest first. Then the unread by when they were
// saved, in the chosen direction. An article no sync has dated yet sorts as
// the oldest, by its file date.
void ArticlesActivity::sortQueue(std::vector<Article>& articles, const bool oldestFirst) {
  const auto newer = [](const Article& a, const Article& b) {
    if (a.saved != b.saved) return a.saved > b.saved;
    return a.modified > b.modified;
  };
  const bool oldest = oldestFirst;
  std::sort(articles.begin(), articles.end(), [&newer, oldest](const Article& a, const Article& b) {
    if (a.started != b.started) return a.started;
    const bool flip = oldest && !a.started;
    if (newer(a, b)) return !flip;
    if (newer(b, a)) return flip;
    return FsHelpers::naturalLess(a.file, b.file);
  });
}

void ArticlesActivity::buildRows() {
  syncSubtitle = syncStatus(articles.size());
  // Row 0 syncs, row 1 flips the order, the last two rows open the archive
  // and the file browser, articles sit between.
  rows.assign(articles.size() + FIRST_ARTICLE_ROW + TRAILING_ROWS, fui::ListItem{});
  rows.front().label = "Sync";
  rows.front().subtitle = syncSubtitle.c_str();
  rows.front().bold = true;
  rows.front().icon = fui::bitmapFromIcon(icon_refresh_cw_24);
  rows[1].label = "Sort";
  rows[1].icon = fui::bitmapFromIcon(icon_sort_24);
  rows[1].value = oldestFirst ? "Oldest first" : "Newest first";
  bool unreadHeadingPlaced = false;
  for (size_t i = 0; i < articles.size(); ++i) {
    auto& row = rows[i + FIRST_ARTICLE_ROW];
    row.label = articles[i].title.c_str();
    if (!articles[i].subtitle.empty()) row.subtitle = articles[i].subtitle.c_str();
    if (!articles[i].progress.empty()) row.value = articles[i].progress.c_str();
    if (i == 0 && articles[i].started) {
      row.sectionHeading = "Continue reading";
    } else if (!articles[i].started && !unreadHeadingPlaced) {
      row.sectionHeading = "Unread";
      unreadHeadingPlaced = true;
    }
  }
  auto& archived = rows[rows.size() - 2];
  archived.label = "Archived";
  archived.icon = fui::bitmapFromIcon(icon_archive_24);
  rows.back().label = "All files";
  rows.back().icon = fui::bitmapFromIcon(icon_folder_24);
  for (size_t i = 0; i < rows.size(); ++i) rows[i].actionValue = static_cast<int16_t>(i);
}

void ArticlesActivity::onEnter() {
  UiListActivity::onEnter();
#if FREEINK_CAP_TOUCH
  app.on(ACTION_PAGE_PREVIOUS, &ArticlesActivity::onPageEvent, this);
  app.on(ACTION_PAGE_NEXT, &ArticlesActivity::onPageEvent, this);
#endif
  // Reading each sidecar and progress file takes a moment on a long queue.
  {
    RenderLock lock;
    GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  }
  oldestFirst = savedOldestFirst();
  loadArticles();
  buildRows();
  quietSelection = std::min(rememberedSelection, listCount() - 1);
  moveSelectionTo(quietSelection);
  requestUpdate();
}

void ArticlesActivity::onExit() {
  const int selected = nav.selected;
  rememberedSelection = selected < 0 ? 0 : selected;
  UiListActivity::onExit();
}

void ArticlesActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
#if FREEINK_CAP_TOUCH
  const int16_t bottomMargin = PAGER_HEIGHT + 2 * PAGER_GAP;
#else
  const int16_t bottomMargin = static_cast<int16_t>(metrics.buttonHintsHeight);
#endif
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0, bottomMargin, 0});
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
  // Titles wrap to two lines, so a rule and a little air keep rows apart.
  props.rowGap = 6;
  props.separatorPaint = fui::Paint::solid(fui::Color::LightGray);
  props.headerText = screen.theme().smallText;
  syncListViewport(screen, props);
#if FREEINK_CAP_TOUCH
  configureSwipeDelete(screen, props);
  // A row that touch selected is not highlighted: it would look pressed.
  if (props.selectedIndex == quietSelection) {
    props.rowStyles = screen.theme().listRow.unset() ? fui::defaultListRowStyles() : screen.theme().listRow;
    props.rowStyles.selected = props.rowStyles.normal;
    props.rowStyles.focused = props.rowStyles.normal;
    props.rowStyles.explicitlySet = true;
  }
#endif
  screen.list(props);

#if FREEINK_CAP_TOUCH
  // Across the foot of the screen: Previous, which articles are showing, and
  // Next. A button with nowhere to go is left out. list() has just measured
  // this page, so the nav's top and row count describe what is on screen.
  const int16_t width = static_cast<int16_t>(renderer.getScreenWidth());
  const int16_t y = static_cast<int16_t>(renderer.getScreenHeight() - PAGER_HEIGHT - PAGER_GAP);
  const int16_t buttonWidth = PAGER_BUTTON_WIDTH;
  const int top = nav.top;
  const int drawn = nav.drawnRows;
  const int count = listCount();
  const int firstArticle = std::max(top, FIRST_ARTICLE_ROW) - FIRST_ARTICLE_ROW + 1;
  const int lastArticle = std::min(top + drawn, count - TRAILING_ROWS) - FIRST_ARTICLE_ROW;
  if (drawn > 0 && lastArticle >= firstArticle) {
    char showing[32];
    if (lastArticle == firstArticle) {
      snprintf(showing, sizeof(showing), "%d of %u", firstArticle, static_cast<unsigned>(articles.size()));
    } else {
      snprintf(showing, sizeof(showing), "%d to %d of %u", firstArticle, lastArticle,
               static_cast<unsigned>(articles.size()));
    }
    fui::TextStyle centered = screen.theme().smallText;
    centered.align = fui::TextAlign::Center;
    const int16_t lineHeight = screen.target().lineHeight(centered.font);
    screen.target().text(fui::Rect{static_cast<int16_t>(2 * PAGER_GAP + buttonWidth),
                                   static_cast<int16_t>(y + (PAGER_HEIGHT - lineHeight) / 2),
                                   static_cast<int16_t>(width - 2 * buttonWidth - 4 * PAGER_GAP), lineHeight},
                         showing, centered);
  }
  pagerButton.styles = screen.theme().button;
  pagerButton.styles.normal.border = fui::Paint::solid(fui::Color::Black);
  pagerButton.styles.normal.borderWidth = 1;
  pagerButton.text = screen.theme().bodyText;
  pagerButton.radius = screen.theme().controlRadius;
  if (top > 0) {
    pagerButton.label = "Previous";
    pagerButton.action = ACTION_PAGE_PREVIOUS;
    screen.button(pagerButton, fui::Rect{PAGER_GAP, y, buttonWidth, PAGER_HEIGHT});
  }
  if (drawn <= 0 || top + drawn < count) {
    pagerButton.label = "Next";
    pagerButton.action = ACTION_PAGE_NEXT;
    screen.button(pagerButton,
                  fui::Rect{static_cast<int16_t>(width - PAGER_GAP - buttonWidth), y, buttonWidth, PAGER_HEIGHT});
  }
#endif
}

#if FREEINK_CAP_TOUCH
// Turns the list a page, as an up or down swipe does.
void ArticlesActivity::onPageEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<ArticlesActivity*>(user);
  self->app.clearTapFlash();
  self->closeSwipeDelete();
  const int rows = self->nav.inputPageRows();
  self->nav.requestScroll(event.action == ACTION_PAGE_NEXT ? rows : -rows);
  self->requestUpdate();
}
#endif

void ArticlesActivity::activateIndex(const int index) {
  if (index < 0 || index >= listCount()) return;
  app.clearTapFlash();  // every row leaves this screen
  quietSelection = index;
  if (index == 0) {
    activityManager.goToArticleSync();
  } else if (index == 1) {
    toggleSort();
  } else if (index == listCount() - 2) {
    Storage.mkdir(readFolderPath());  // empty until the first article is archived
    activityManager.goToFileBrowser(readFolderPath());
  } else if (index == listCount() - 1) {
    activityManager.goToFileBrowser("/");
  } else {
    activityManager.goToReader(articlePath(index - FIRST_ARTICLE_ROW));
  }
}

// Flips the unread between newest and oldest saved, and remembers the choice.
void ArticlesActivity::toggleSort() {
  {
    RenderLock lock(*this);
    oldestFirst = !oldestFirst;
    sortArticles();
    buildRows();
  }
  if (!Storage.writeFile(SORT_STATE, String(oldestFirst ? "{\"oldest\":true}" : "{\"oldest\":false}"))) {
    LOG_ERR("ART", "Sort choice not saved");
  }
  requestUpdate(true);
}

#if FREEINK_CAP_TOUCH
fui::BitmapRef ArticlesActivity::swipeDeleteIcon() const { return fui::bitmapFromIcon(icon_archive_24); }

// Swiping an article away archives it: the book moves to the Read folder and
// the plugin is told it was finished, which archives it in Instapaper the
// next time the reader is online.
void ArticlesActivity::swipeDelete(const int index) {
  if (!canSwipeDelete(index)) return;
  const std::string archived = archiveBookToReadFolder(articlePath(index - FIRST_ARTICLE_ROW));
  if (archived.empty()) {
    LOG_ERR("ART", "Archive failed: %s", articles[index - FIRST_ARTICLE_ROW].file.c_str());
    closeSwipeDelete();
    return;
  }
  if (pluginevents::anySubscriber(pluginevents::Event::ReaderExit)) {
    const pluginevents::Var vars[] = {{"book", archived.c_str()}, {"percent", "100"}, {"end_percent", "100"}};
    pluginevents::emit(pluginevents::Event::ReaderExit, vars, 3);
  }
  closeSwipeDelete();
  {
    RenderLock lock(*this);
    loadArticles();
    buildRows();
    if (const int selected = nav.selected; selected >= listCount()) nav.selected = listCount() - 1;
    nav.follow(listCount());
  }
  requestUpdate(true);
}
#endif

void ArticlesActivity::onBackButton() { onGoHome(HomeMenuItem::FILE_BROWSER); }
