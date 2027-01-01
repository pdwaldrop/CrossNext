#pragma once

class GfxRenderer;
class Page;

namespace simulator {
// With CROSSPOINT_SIM_CONTROL set, prints each word on the page and its box, so a script can tap one.
void reportPageWords(const Page& page, const GfxRenderer& renderer, int fontId, int left, int top);
}  // namespace simulator
