#pragma once
#include <algorithm>
#include <functional>
#include <vector>

#include "./FileBrowserActivity.h"
#include "RecentBooksStore.h"
#include "activities/Activity.h"
#include "components/CoverGridHomeUi.h"
#include "components/OptionPopup.h"
#include "util/ButtonNavigator.h"

struct Rect;

class HomeActivity final : public Activity {
  std::unique_ptr<CoverGridHomeUi> coverGridUi;
  ButtonNavigator buttonNavigator;
  int selectorIndex = 0;
  bool recentsLoading = false;
  bool recentsLoaded = false;
  bool firstRenderDone = false;
  bool hasOpdsServers = false;
  bool hasPlugins = false;
  // The home "library" slot (index 2) shows Plugins while the plugin system is
  // enabled, otherwise OPDS when a server is configured. NONE hides the slot.
  // NetworkModeSelectionActivity lists OPDS in exactly the other cases.
  HomeMenuItem slotItem() const {
    if (hasPlugins) return HomeMenuItem::PLUGINS;
    return hasOpdsServers ? HomeMenuItem::OPDS_BROWSER : HomeMenuItem::NONE;
  }
  bool hasContinueReading = false;
  int continueReadingProgress = -1;
  bool coverRendered = false;      // Track if cover has been rendered once
  bool coverBufferStored = false;  // Track if cover buffer is stored
  uint8_t* coverBuffer = nullptr;  // HomeActivity's own buffer for cover image
  size_t coverBufferSize = 0;      // Bytes allocated to coverBuffer
  // Output polarity the snapshot was taken in (night mode stores images pre-inverted).
  bool coverBufferInverted = false;
  // Logical rect last passed to drawRecentBookCover. The cover snapshot only
  // needs to cover this region, not the entire framebuffer, so we cache the
  // tile instead of all 48 KB. Set in render() before the call.
  int coverRectX = 0;
  int coverRectY = 0;
  int coverRectW = 0;
  int coverRectH = 0;
  std::vector<RecentBook> recentBooks;
  const HomeMenuItem initialMenuItem;
  const bool cleanInitialRefresh;

  // Menu rows below the recent books, in display order. Compact themes drop
  // the library slot and File Transfer.
  static std::vector<HomeMenuItem> menuOrder(HomeMenuItem slot, bool compact) {
    std::vector<HomeMenuItem> items = {HomeMenuItem::FILE_BROWSER, HomeMenuItem::LIBRARY, HomeMenuItem::BINDERY};
    if (!compact) {
      if (slot != HomeMenuItem::NONE) items.push_back(slot);
      items.push_back(HomeMenuItem::FILE_TRANSFER);
    }
    items.push_back(HomeMenuItem::SETTINGS_MENU);
    return items;
  }

  // Convert HomeMenuItem to menu index (used in onEnter); a hidden item maps to the first row.
  static int menuItemToIndex(HomeMenuItem item, HomeMenuItem slot, bool compact) {
    const auto items = menuOrder(slot, compact);
    const auto it = std::find(items.begin(), items.end(), item);
    if (it != items.end()) return static_cast<int>(it - items.begin());
    if (item == HomeMenuItem::OPDS_BROWSER && !compact) {
      const auto ft = std::find(items.begin(), items.end(), HomeMenuItem::FILE_TRANSFER);
      if (ft != items.end()) return static_cast<int>(ft - items.begin());
    }
    return 0;
  }

  // Convert menu index to HomeMenuItem (used in loop)
  static HomeMenuItem indexToMenuItem(int idx, HomeMenuItem slot, bool compact) {
    const auto items = menuOrder(slot, compact);
    return idx >= 0 && idx < static_cast<int>(items.size()) ? items[idx] : HomeMenuItem::NONE;
  }
  static bool compactMenu();
  void onRecentBookSelected(const std::string& path);
  void onFileBrowserOpen();
  void onLibraryOpen();
  void onSettingsOpen();
  void onFileTransferOpen();
  void onOpdsBrowserOpen();
  void onBinderyOpen();
  void onPluginsOpen();
  void openMenuItem(HomeMenuItem item);

  // Direct-button home (metrics.homeDirectButtons): no cursor, the front
  // buttons are the menu and the side buttons open the rest in a popup.
  OptionPopup morePopup;
  std::vector<HomeMenuItem> moreItems;
  void loopDirectButtons();
  void openMoreMenu();
  // The four front-button actions in Back, Confirm, Left, Right order.
  MappedInputManager::Labels directButtonLabels(const char*& resume) const;

  int getMenuItemCount() const;
  void renderMenu(const Rect& content, int pageHeight);
  bool storeCoverBuffer();    // Store frame buffer for cover image
  bool restoreCoverBuffer();  // Restore frame buffer from stored cover
  void freeCoverBuffer();     // Free the stored cover buffer
  void loadRecentBooks(int maxBooks);
  void loadRecentCovers(int coverHeight);
  void fillCoverGridFromLibrary();
  void resolveGridCoverPaths();
  void loadGridCover(RecentBook& book, int height, bool& showingLoading, Rect& popupRect);

 public:
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem initialMenuItemValue = HomeMenuItem::NONE, bool cleanInitialRefresh = false)
      : Activity("Home", renderer, mappedInput),
        initialMenuItem(initialMenuItemValue),
        cleanInitialRefresh(cleanInitialRefresh) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
};
