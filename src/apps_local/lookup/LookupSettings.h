#pragma once

#include <PersistableStore.h>

#include <string>

namespace onlinelookup {

class Settings final : public PersistableStore<Settings> {
 public:
  static constexpr size_t MAX_KEY = 256;
  static constexpr size_t MAX_MODEL = 64;

  static const char* getFilePath() { return "/.crosspoint/ai.json"; }
  static Settings& get() { return getLoadedInstance(); }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);
  void update(std::string newKey, std::string newModel);

  std::string key;
  std::string model = DEFAULT_MODEL;

 private:
  static constexpr char DEFAULT_MODEL[] = "gemini-flash-lite-latest";
};

}  // namespace onlinelookup
