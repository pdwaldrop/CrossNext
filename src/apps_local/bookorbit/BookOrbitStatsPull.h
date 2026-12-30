#pragma once

#include <ArduinoJson.h>

#include <functional>
#include <string>

#include "BookOrbitUpload.h"

namespace readingstats {
class Repository;
}

namespace bookorbit {

class Store;

using Fetch = std::function<int(const char* method, const std::string& path, const std::string& body,
                                const JsonDocument& filter, JsonDocument& result)>;

UploadResult pullReading(readingstats::Repository& journal, const UploadTarget& target, const Fetch& fetch,
                         const std::function<bool()>& cancelled);

UploadResult pullReadingStats(const Store& account, const std::function<bool()>& cancelled);

}  // namespace bookorbit
