#pragma once

#include <FreeInkUICore.h>

#include <string>

class GfxRenderer;

// A book's cover at a fixed slot, as the library cover grid draws it.
namespace book_cover {

// The cached thumb at `thumbPath` (empty: none) filled into the slot, or a
// typeset tile with the title and author when there is no usable thumb; both
// inside a rounded 1px frame.
void draw(const GfxRenderer& renderer, freeink::ui::Rect cover, const std::string& thumbPath,
          const std::string& title, const std::string& author, int radius);

// A typeset cover: the title from the top-left corner, a short rule and the
// author anchored to the bottom-left. No frame.
void drawTypeTile(const GfxRenderer& renderer, freeink::ui::Rect tile, const std::string& title,
                  const std::string& author);

}  // namespace book_cover
