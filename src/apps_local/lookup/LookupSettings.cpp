#include "LookupSettings.h"

#include <ObfuscationUtils.h>

#include <algorithm>

namespace onlinelookup {
namespace {
std::string clean(std::string value, const size_t limit) {
  std::erase_if(value, [](const unsigned char c) { return c <= ' ' || c >= 0x7F; });
  return value.size() > limit ? std::string() : value;
}
}  // namespace

void Settings::toJson(JsonDocument& doc) const {
  doc["password_obf"] = obfuscation::obfuscateToBase64(key);
  doc["model"] = model;
}

bool Settings::fromJson(JsonVariantConst doc) {
  if (!doc.is<JsonObjectConst>()) return false;
  bool resave = false, valid = false;
  key = clean(extractPassword(doc, resave, MAX_KEY, valid), MAX_KEY);
  model = clean(doc["model"] | "", MAX_MODEL);
  if (model.empty()) model = DEFAULT_MODEL;
  if (resave) requestResave();
  return true;
}

void Settings::update(std::string newKey, std::string newModel) {
  key = clean(std::move(newKey), MAX_KEY);
  model = clean(std::move(newModel), MAX_MODEL);
  if (model.empty()) model = DEFAULT_MODEL;
  saveToFile(true);
}

}  // namespace onlinelookup
