#include "BookCover.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalStorage.h>

#include <algorithm>
#include <iterator>
#include <vector>

#include "components/themes/BaseTheme.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace book_cover {

void draw(const GfxRenderer& renderer, const fui::Rect cover, const std::string& thumbPath, const std::string& title,
          const std::string& author, const int radius) {
  const Rect slot{cover.x, cover.y, cover.width, cover.height};
  bool drawn = false;
  if (!thumbPath.empty()) {
    HalFile file;
    if (Storage.openFileForRead("COV", thumbPath, file)) {
      Bitmap bitmap(file);
      // A failed generation leaves an empty thumb behind; it fails here and
      // falls through to the type tile.
      if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
        drawn = BaseTheme::drawCoverThumbFill(renderer, bitmap, slot);
      }
      file.close();
    }
  }
  if (drawn) {
    // Same rounded frame as the type tiles.
    BaseTheme::roundCoverCorners(renderer, slot, radius);
    renderer.drawRoundedRect(cover.x, cover.y, cover.width, cover.height, 1, radius, true);
  } else {
    renderer.drawRoundedRect(cover.x, cover.y, cover.width, cover.height, 1, radius, true);
    drawTypeTile(renderer, cover, title, author);
  }
}

// Never cut: the title steps down through the italic serifs (12, then 10 pt)
// to the 8pt sans until the whole text fits; only a title too long even for
// that is ellipsized.
void drawTypeTile(const GfxRenderer& renderer, const fui::Rect tile, const std::string& title,
                  const std::string& author) {
  // Safe margin, about a tenth of the cover width on every side (14px on
  // X3, 13 on X4), so the type sits well inside the frame like a printed cover.
  const int PAD = std::max(12, tile.width / 10);
  constexpr int RULE_SPACE = 12;  // rule plus the space around it
  constexpr int RULE_WIDTH = 16;
  constexpr int MAX_LINES = 16;
  struct TitleFont {
    int id;
    EpdFontFamily::Style style;
  };
  // CAPTION is an italic-only face, drawn with REGULAR.
  constexpr TitleFont TITLE_FONTS[] = {{SERIF_12_FONT_ID, EpdFontFamily::ITALIC},
                                       {SERIF_10_FONT_ID, EpdFontFamily::REGULAR},
                                       {SMALL_FONT_ID, EpdFontFamily::REGULAR}};
  const int width = tile.width - 2 * PAD;
  const int height = tile.height - 2 * PAD;
  const int authorLineHeight = renderer.getLineHeight(SMALL_FONT_ID);

  auto authorLines = author.empty() ? std::vector<std::string>{}
                                    : renderer.wrappedText(SMALL_FONT_ID, author.c_str(), width, MAX_LINES);
  TitleFont titleFont = TITLE_FONTS[std::size(TITLE_FONTS) - 1];
  std::vector<std::string> titleLines;
  for (const TitleFont font : TITLE_FONTS) {
    titleFont = font;
    titleLines = renderer.wrappedText(font.id, title.c_str(), width, MAX_LINES, font.style);
    const int needed = static_cast<int>(titleLines.size()) * renderer.getLineHeight(font.id) +
                       (authorLines.empty() ? 0 : RULE_SPACE + static_cast<int>(authorLines.size()) * authorLineHeight);
    if (needed <= height) break;
  }
  const int titleLineHeight = renderer.getLineHeight(titleFont.id);
  // Still too tall at the smallest size: the author keeps up to two lines and
  // the title takes what is left, ellipsized.
  auto blockHeight = [&] {
    return static_cast<int>(titleLines.size()) * titleLineHeight +
           (authorLines.empty() ? 0 : RULE_SPACE + static_cast<int>(authorLines.size()) * authorLineHeight);
  };
  if (blockHeight() > height) {
    if (authorLines.size() > 2) authorLines = renderer.wrappedText(SMALL_FONT_ID, author.c_str(), width, 2);
    const int authorSpace =
        authorLines.empty() ? 0 : RULE_SPACE + static_cast<int>(authorLines.size()) * authorLineHeight;
    const int titleMax = std::max(1, (height - authorSpace) / titleLineHeight);
    titleLines = renderer.wrappedText(titleFont.id, title.c_str(), width, titleMax, titleFont.style);
  }

  const int x = tile.x + PAD;
  int y = tile.y + PAD;
  for (const auto& line : titleLines) {
    renderer.drawText(titleFont.id, x, y, line.c_str(), true, titleFont.style);
    y += titleLineHeight;
  }
  if (authorLines.empty()) return;
  // The fit check above guarantees the author block clears the title.
  y = tile.y + tile.height - PAD - static_cast<int>(authorLines.size()) * authorLineHeight;
  renderer.drawLine(x, y - RULE_SPACE / 2, x + RULE_WIDTH, y - RULE_SPACE / 2, true);
  for (const auto& line : authorLines) {
    renderer.drawText(SMALL_FONT_ID, x, y, line.c_str(), true);
    y += authorLineHeight;
  }
}

}  // namespace book_cover
