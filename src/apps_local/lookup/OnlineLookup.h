#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace onlinelookup {

enum class Status : uint8_t { Ok, NotFound, Failed, KeyRejected, ModelMissing, Busy, LowMemory, Cancelled, OnlyBook };

struct Answer {
  std::string title;
  std::string text;
};

struct Passage {
  const std::string& selection;
  const char* sentence;
  const char* book;
  const char* author;
  const char* chapter;
  const std::string& nearby;
  int percent;
};

struct ReadingPosition {
  int percent = 0;
  std::function<std::string()> nearby;
};

using Headers = std::vector<std::pair<const char*, std::string>>;
// Appends the response body to the last argument and returns the HTTP status, or a negative Status.
using Transport =
    std::function<int(const char* method, const std::string& url, const Headers&, const std::string&, std::string&)>;

constexpr int transportError(Status status) { return -static_cast<int>(status); }

// With a key, the model names the article first. What it replied is left in named for the log.
Status wikipedia(const Transport& send, const Passage& passage, const char* languageTag, const std::string& key,
                 const std::string& model, Answer& answer, std::string& named);
Status explain(const Transport& send, const Passage& passage, const char* language, const std::string& key,
               const std::string& model, Answer& answer);

// A keyed request that outlasts its limit leaves the rest of the lookup's time to the others.
Transport httpTransport(const std::function<bool()>& cancelled, uint32_t keyedLimitMs);

}  // namespace onlinelookup
