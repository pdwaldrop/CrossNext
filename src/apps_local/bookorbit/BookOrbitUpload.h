#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <functional>
#include <string>

namespace bookorbit {

enum class UploadResult : uint8_t { Done, Cancelled, Unsupported, Failed };

struct UploadTarget {
  uint64_t account = 0;
  std::string deviceId;
  std::string firmware;
};

using UploadPost = std::function<int(const char* path, const std::string& body, std::string& response)>;
using Fetch = std::function<int(const char* method, const std::string& path, const std::string& body,
                                const char* filter, JsonDocument& result)>;

std::string beginDeviceBody(const UploadTarget& target);
std::string beginUploadBody(const UploadTarget& target);

enum class UploadAnswer : uint8_t { Invalid, Accepted, NoMatch };

UploadAnswer readUploadAnswer(const std::string& response);

}  // namespace bookorbit
