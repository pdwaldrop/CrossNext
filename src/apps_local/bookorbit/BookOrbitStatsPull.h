#pragma once

#include <ArduinoJson.h>

#include <functional>
#include <string>

#include "BookOrbitUpload.h"

namespace readingstats {
class Repository;
}

namespace bookorbit {

class Connection;
class Store;

constexpr int64_t PULL_INTERVAL = 12 * 3600;
constexpr int64_t PULL_RETRY = 3600;

UploadResult pullReading(readingstats::Repository& journal, const UploadTarget& target, const Fetch& fetch,
                         const std::function<bool()>& cancelled);

UploadResult pullReadingStats(const Store& account, Connection& connection, const std::function<bool()>& cancelled);

bool pullDue(uint64_t account, int64_t now);
void pullAgainAfter(uint64_t account, int64_t now, int64_t seconds);

void refreshReadingStats(const Store& account, Connection& connection, const std::function<bool()>& cancelled);

}  // namespace bookorbit
