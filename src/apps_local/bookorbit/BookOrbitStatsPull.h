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

UploadResult pullReading(readingstats::Repository& journal, const UploadTarget& target, const Fetch& fetch,
                         const std::function<bool()>& cancelled);

UploadResult pullReadingStats(const Store& account, const std::function<bool()>& cancelled);

}  // namespace bookorbit
