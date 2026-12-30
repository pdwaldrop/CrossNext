#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace onlinelookup {

struct NearbyWord {
  uint32_t start;
  uint32_t end;
  const char* text;
  bool hyphenated;
  bool startsParagraph;
};

inline void appendWords(std::vector<NearbyWord>& words, std::string& out) {
  std::sort(words.begin(), words.end(), [](const NearbyWord& a, const NearbyWord& b) { return a.start < b.start; });
  uint32_t end = 0;
  bool hyphenated = false;
  for (const auto& word : words) {
    if (!out.empty()) {
      if (hyphenated && out.back() == '-') out.pop_back();
      if (word.startsParagraph)
        out += '\n';
      else if (!hyphenated && (!end || word.start > end))
        out += ' ';
    }
    out += word.text;
    end = word.end;
    hyphenated = word.hyphenated;
  }
}

inline void keepTail(std::string& text, const size_t limit) {
  if (text.size() <= limit) return;
  const size_t cut = text.find_first_of(" \n", text.size() - limit);
  text.erase(0, cut == std::string::npos ? text.size() : cut + 1);
}

}  // namespace onlinelookup
