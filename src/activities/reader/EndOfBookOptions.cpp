#include "EndOfBookOptions.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "ReaderUtils.h"
// ReaderUtils.h pulls in ActivityManager.h, which only forward-declares Activity while holding
// std::unique_ptr<Activity> members. Destroying that unique_ptr needs the complete type, so the
// definition must be visible here.
#include "activities/Activity.h"
#include "components/BookCover.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"
#include "util/ButtonNavigator.h"
#include "util/NextBookFinder.h"

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_ROW = 1;
// Label lines under a cover, as in the library grid.
constexpr int COVER_LABEL_GAP = 6;
constexpr int COVER_AUTHOR_GAP = -2;  // the UI font's line box carries enough leading

// Display name without the file extension, mirroring the file browser rows
std::string displayName(const std::string& filename) {
  const auto pos = filename.rfind('.');
  return filename.substr(0, pos);
}

// Titles and authors from the library index, the same text the Library shows.
// Leaves both empty for a book the index does not hold (or with no index at all).
void lookUpIndexText(const std::string* paths, const size_t count, std::string* titles, std::string* authors) {
  library::LibraryIndexFile index;
  if (count == 0 || !index.open(library::libraryIndexPath())) return;
  library::BookIdentity identities[EndOfBookOptions::MAX_SUGGESTIONS];
  uint16_t rows[EndOfBookOptions::MAX_SUGGESTIONS];
  const size_t n = std::min(count, EndOfBookOptions::MAX_SUGGESTIONS);
  for (size_t i = 0; i < n; i++) {
    identities[i].pathHash = library::clixPathHash(paths[i].data(), paths[i].size());
    identities[i].fileSize = 0;  // unknown: match on the path hash alone
  }
  if (!index.recentRowsFor(identities, n, rows)) return;
  for (size_t i = 0; i < n; i++) {
    if (rows[i] == 0xFFFF) continue;
    const uint16_t ordinal = index.ordinalForRow(library::SortOrder::RecentAsc, rows[i]);
    library::ClixRecord record;
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readTitle(record, titles[i])) {
      titles[i].clear();
      continue;
    }
    if (!index.readAuthor(record, authors[i])) authors[i].clear();
  }
}
}  // namespace

EndOfBookOptions::EndOfBookOptions(GfxRenderer& renderer) : UiAppHost(renderer), renderer(renderer) {}

void EndOfBookOptions::loadOnce(const std::string& currentBookPath) {
  if (isLoaded.load(std::memory_order_acquire)) {
    return;
  }
  folder = FsHelpers::extractFolderPath(currentBookPath);
  names = NextBookFinder::findNextBooks(currentBookPath, MAX_SUGGESTIONS);
  selector.store(0, std::memory_order_relaxed);
  if (!names.empty()) {
    // One-time app setup on the render task, before the first render/route.
    resetUi();
    app.on(ACTION_ROW, &EndOfBookOptions::onRowEvent, this);
    app.setScreen(&EndOfBookOptions::listScreen, this);
    buildRowItems();
  }
  // Release-publish so the main task, which gates all access on isLoaded, never
  // observes a partially built list (rowItems/rowLabels included)
  isLoaded.store(true, std::memory_order_release);
}

// Populates rowLabels/rowItems from names + the trailing "Home" row. Called
// once here since names never changes after loadOnce() completes.
void EndOfBookOptions::buildRowItems() {
  rowCount = 0;
  // Titles are read into rowLabels first; a book without one falls back to its filename.
  std::string paths[MAX_SUGGESTIONS];
  const size_t suggestionCount = std::min(names.size(), MAX_SUGGESTIONS);
  for (auto& label : rowLabels) label.clear();
  for (auto& author : rowAuthors) author.clear();
  for (size_t i = 0; i < suggestionCount; i++) paths[i] = fullPath(i);
  lookUpIndexText(paths, suggestionCount, rowLabels, rowAuthors);
  // Covers only where a thumb at the grid's size already exists; nothing is
  // generated here, the same as the library grid.
  coverGrid = UITheme::getInstance().getMetrics().libraryCoverGrid;
  coverHeight = coverGrid ? UITheme::getInstance().libraryCoverHeight(renderer) : 0;
  for (size_t i = 0; i < suggestionCount; i++) {
    rowCovers[i] = coverGrid ? bookThumbPath(paths[i], coverHeight) : std::string();
    if (!rowCovers[i].empty() && !Storage.exists(rowCovers[i].c_str())) rowCovers[i].clear();
  }
  for (const auto& name : names) {
    if (rowCount >= MAX_ROWS) break;
    if (rowLabels[rowCount].empty()) rowLabels[rowCount] = displayName(name);
    fui::ListItem item;
    item.label = rowLabels[rowCount].c_str();
    item.actionValue = static_cast<int16_t>(rowCount);
    rowItems[rowCount] = item;
    rowCount++;
  }
  if (rowCount < MAX_ROWS) {
    rowLabels[rowCount] = tr(STR_EOB_HOME);
    fui::ListItem item;
    item.label = rowLabels[rowCount].c_str();
    item.actionValue = static_cast<int16_t>(rowCount);
    rowItems[rowCount] = item;
    rowCount++;
  }
}

bool EndOfBookOptions::menuActive() const { return isLoaded.load(std::memory_order_acquire) && !names.empty(); }

std::string EndOfBookOptions::fullPath(const size_t index) const {
  if (index >= names.size()) {
    return {};
  }
  return folder == "/" ? "/" + names[index] : folder + "/" + names[index];
}

void EndOfBookOptions::onRowEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<EndOfBookOptions*>(user);
  if (event.value < 0 || event.value > static_cast<int16_t>(self->names.size())) return;
  self->selector.store(event.value, std::memory_order_relaxed);
  // The tapped row leaves this screen (open book or home); a lingering flash
  // would gray an unrelated element on the next render.
  self->app.clearTapFlash();
  self->tappedRow = event.value;
}

EndOfBookOptions::Action EndOfBookOptions::handleMenuInput(const MappedInputManager& input, std::string* openPath) {
  // Touch goes through the FreeInkApp: render() registered the row hit rects;
  // route the snapshot and let onRowEvent record the tapped row.
  tappedRow = -1;
  const auto route = routeTouch(input);
  // cppcheck can't see that route() dispatches into onRowEvent (registered via
  // app.on(ACTION_ROW, ...)), which sets tappedRow, so it flags this as always false.
  // cppcheck-suppress knownConditionTrueFalse
  if (route && tappedRow >= 0) {
    if (tappedRow < static_cast<int>(names.size())) {
      if (openPath) {
        *openPath = fullPath(tappedRow);
      }
      return Action::OpenBook;
    }
    return Action::GoHome;  // "Home" row tapped
  }
  if (route.routed && app.invalidated()) {
    return Action::Redraw;
  }

  const int selectedIndex = selector.load(std::memory_order_relaxed);
  if (input.wasReleased(MappedInputManager::Button::Confirm)) {
    if (selectedIndex < static_cast<int>(names.size())) {
      if (openPath) {
        *openPath = fullPath(selectedIndex);
      }
      return Action::OpenBook;
    }
    return Action::GoHome;  // "Home" entry selected
  }

  // Short-press Back returns to the last page; a long press falls through to the
  // reader's own handler (file browser). Home is reached through the list's Home entry.
  if (input.wasReleased(MappedInputManager::Button::Back) && input.getHeldTime() < ReaderUtils::GO_HOME_MS) {
    return Action::LastPage;
  }

  // Selection movement on the standard list navigation buttons (side Up/Down plus front
  // Left/Right, orientation swap included). It follows the reader's page-turn semantics
  // (press-triggered by default, release-triggered when a long-press behavior is
  // configured, same rule as ReaderUtils::detectPageTurn). This matters on entry: with
  // press-triggered turns, the press that turned the final page already fired in the
  // reader, and its release must not double-fire into this menu.
  const bool usePress = SETTINGS.longPressButtonBehavior == CrossPointSettings::OFF;
  const auto triggered = [&](const MappedInputManager::Button button) {
    return usePress ? input.wasPressed(button) : input.wasReleased(button);
  };
  const int itemCount = static_cast<int>(names.size()) + 1;  // + "Home" entry
  if (triggered(MappedInputManager::Button::NavPrevious)) {
    selector.store(ButtonNavigator::previousIndex(selectedIndex, itemCount), std::memory_order_relaxed);
    return Action::Redraw;
  }
  if (triggered(MappedInputManager::Button::NavNext)) {
    selector.store(ButtonNavigator::nextIndex(selectedIndex, itemCount), std::memory_order_relaxed);
    return Action::Redraw;
  }
  return Action::None;
}

void EndOfBookOptions::listScreen(UiScreen& screen, void* user) {
  static_cast<EndOfBookOptions*>(user)->buildListScreen(screen);
}

void EndOfBookOptions::buildListScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Same layout math as render(): the list band starts under the title/subtitle it
  // draws, and stops above the button hints (the safe-area bottom edge).
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int titleY = safe.y + safe.height / 8;
  const int subtitleY = titleY + renderer.getLineHeight(UI_12_FONT_ID) + metrics.verticalSpacing;
  const int listTop = subtitleY + renderer.getLineHeight(UI_10_FONT_ID) + metrics.verticalSpacing * 2;
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(listTop), static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height) + metrics.verticalSpacing),
      static_cast<int16_t>(safe.x)});

  const int selected = selector.load(std::memory_order_relaxed);
  const int bookCount = static_cast<int>(names.size());
  int firstListRow = 0;
  if (coverGrid && coverHeight > 0) {
    // One row of covers in the library grid's slots (three columns, the
    // library's cover size), with the title and author under each cover.
    constexpr int FRAME_ROOM = 4;  // the selection frame drawn around a cover
    const int coverW = coverHeight * UITheme::COVER_ASPECT_WIDTH / UITheme::COVER_ASPECT_HEIGHT;
    const int rowHeight = coverHeight + COVER_LABEL_GAP + renderer.getLineHeight(UI_10_FONT_ID) + COVER_AUTHOR_GAP +
                          renderer.getLineHeight(SMALL_FONT_ID);
    const fui::Rect band = screen.takeTop(static_cast<int16_t>(FRAME_ROOM + rowHeight + metrics.verticalSpacing));
    const fui::Rect frameRect = screen.frame().screen();
    const int side = metrics.contentSidePadding;
    const fui::Rect rect{static_cast<int16_t>(frameRect.x + side), static_cast<int16_t>(band.y + FRAME_ROOM),
                         static_cast<int16_t>(frameRect.width - 2 * side), static_cast<int16_t>(rowHeight)};
    fui::CoverGridProps grid;
    grid.itemProvider = &EndOfBookOptions::gridItem;
    grid.itemProviderUserData = this;
    grid.coverPainter = &EndOfBookOptions::gridCover;
    grid.coverPainterUserData = this;
    grid.count = static_cast<uint16_t>(bookCount);
    grid.selectedIndex = static_cast<int16_t>(selected < bookCount ? selected : -1);
    grid.action = ACTION_ROW;
    grid.inputMask = fui::InputTouch;  // physical buttons stay in handleMenuInput()
    // The painter draws the cover, its label and the selection.
    grid.cellStyles = fui::plainStyles();
    grid.columns = static_cast<uint8_t>(MAX_SUGGESTIONS);
    grid.columnLayout = fui::CoverGridColumnLayout::EqualWidth;
    grid.cellInset = fui::Insets{};
    grid.scrollIndicator = false;
    grid.coverSize = fui::Size{static_cast<int16_t>(coverW), static_cast<int16_t>(coverHeight)};
    grid.rowHeight = static_cast<int16_t>(rowHeight);
    grid.gap = static_cast<int16_t>(metrics.tabSpacing);
    grid.rowGap = 0;
    grid.labelHeight = 0;
    grid.minTouchSize = screen.theme().minTouchSize;
    fui::coverGrid(screen.frame(), rect, grid);
    firstListRow = bookCount;  // only the Home row stays a list row
  }

  // rowLabels/rowItems were built once in loadOnce() (see buildRowItems())
  // and reused here on every repaint.
  fui::ListProps props;
  props.items = rowItems + firstListRow;
  props.count = static_cast<uint16_t>(rowCount - firstListRow);
  props.selectedIndex = static_cast<int16_t>(selected >= firstListRow ? selected - firstListRow : -1);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in handleMenuInput()
  screen.list(props);
}

fui::CoverGridItem EndOfBookOptions::gridItem(const uint16_t index, void*) {
  // No title: the painter draws its own label under the cover.
  return fui::coverGridItem(nullptr, index);
}

bool EndOfBookOptions::gridCover(fui::DrawTarget&, const fui::Rect rect, const fui::CoverGridItem&,
                                 const uint16_t index, void* user) {
  static_cast<const EndOfBookOptions*>(user)->paintCoverCell(rect, index);
  return true;
}

// Same cell as the library grid: the cover (or type tile), a frame around the
// selected one, and the title and author lines under it.
void EndOfBookOptions::paintCoverCell(const fui::Rect cover, const int index) const {
  if (index < 0 || index >= static_cast<int>(std::min(names.size(), MAX_SUGGESTIONS))) return;
  const std::string& title = rowLabels[index];
  const std::string& author = rowAuthors[index];
  const int radius = UITheme::getInstance().getMetrics().controlRadius;
  book_cover::draw(renderer, cover, rowCovers[index], title, author, radius);

  if (index == selector.load(std::memory_order_relaxed)) {
    constexpr int FRAME_GAP = 4;
    constexpr int FRAME_WIDTH = 3;
    renderer.drawRoundedRect(cover.x - FRAME_GAP, cover.y - FRAME_GAP, cover.width + 2 * FRAME_GAP,
                             cover.height + 2 * FRAME_GAP, FRAME_WIDTH, radius, true);
  }

  const int titleY = cover.y + cover.height + COVER_LABEL_GAP;
  const std::string label = renderer.truncatedText(UI_10_FONT_ID, title.c_str(), cover.width);
  renderer.drawText(UI_10_FONT_ID, cover.x, titleY, label.c_str(), true);
  if (author.empty()) return;
  const int authorY = titleY + renderer.getLineHeight(UI_10_FONT_ID) + COVER_AUTHOR_GAP;
  const std::string byline = renderer.truncatedText(SMALL_FONT_ID, author.c_str(), cover.width);
  renderer.drawText(SMALL_FONT_ID, cover.x, authorY, byline.c_str(), true);
}

void EndOfBookOptions::render(GfxRenderer& renderer, const MappedInputManager& input) {
  const auto& metrics = UITheme::getInstance().getMetrics();

  if (!menuActive()) {
    // No suggestions: the historical plain end screen. 3/8 of the screen height matches
    // the previous fixed position on the 480x800 panel and scales to other resolutions.
    renderer.drawCenteredText(UI_12_FONT_ID, renderer.getScreenHeight() * 3 / 8, tr(STR_END_OF_BOOK), true,
                              EpdFontFamily::BOLD);
    return;
  }

  // Suggestion menu: title, list (+ Home entry) and button hints. The hints are drawn at
  // the physical front buttons, which is a logical side/top edge in the rotated
  // orientations — lay out inside the safe area so nothing hides behind them. Vertical
  // positions derive from the safe-area height and font line heights so other panel
  // resolutions scale (review request on #2532).
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int titleY = safe.y + safe.height / 8;
  const int subtitleY = titleY + renderer.getLineHeight(UI_12_FONT_ID) + metrics.verticalSpacing;

  UITheme::drawCenteredText(renderer, safe, UI_12_FONT_ID, titleY, tr(STR_END_OF_BOOK), true, EpdFontFamily::BOLD);
  UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, subtitleY, tr(STR_EOB_CONTINUE_WITH));

  // The list renders through the FreeInkApp so its rows register touch hit
  // rects; renderUi re-derives the device context, picking up any rotation
  // since construction (reader menu rotate).
  renderUi();

  const auto labels = input.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
