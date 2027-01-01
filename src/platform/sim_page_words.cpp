#ifdef SIMULATOR

#include "sim_page_words.h"

#include <Epub/Page.h>
#include <GfxRenderer.h>

#include <cstdio>
#include <cstdlib>

namespace simulator {

void reportPageWords(const Page& page, const GfxRenderer& renderer, const int fontId, const int left, const int top) {
  if (!std::getenv("CROSSPOINT_SIM_CONTROL")) return;
  std::fprintf(stderr, "[SIM] page\n");
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const auto& block = line.getBlock();
    if (!block || !block->valid()) continue;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const auto box = block->wordGeometry(renderer, fontId, i);
      std::fprintf(stderr, "[SIM] word %d %d %d %d %s\n", left + line.xPos + block->wordXpos(i) + block->wordXOffset(i),
                   top + line.yPos + box.y, box.width, box.height, block->wordText(i));
    }
  }
  std::fprintf(stderr, "[SIM] page end\n");
}

}  // namespace simulator

#endif
