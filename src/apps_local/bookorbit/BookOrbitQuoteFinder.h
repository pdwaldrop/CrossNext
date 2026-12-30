#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

class Epub;

namespace bookorbit {

struct Quote {
  std::string_view place;
  std::string_view text;
  uint32_t start = UINT32_MAX;
  uint32_t end = UINT32_MAX;
};

int quoteSpine(std::string_view place);

// Fills the visible text range of every quote in the chapter whose text is found, nearest to its place.
bool locateQuotes(const std::shared_ptr<Epub>& book, int spine, Quote* const* quotes, size_t count);

}  // namespace bookorbit
