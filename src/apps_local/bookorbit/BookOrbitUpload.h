#pragma once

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

using UploadPost = std::function<int(const std::string& body, std::string& response)>;

std::string beginUploadBody(const UploadTarget& target);

enum class UploadAnswer : uint8_t { Invalid, Accepted, NoMatch };

UploadAnswer readUploadAnswer(const std::string& response);

}  // namespace bookorbit
