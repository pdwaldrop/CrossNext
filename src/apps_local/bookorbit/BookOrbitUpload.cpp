#include "BookOrbitUpload.h"

namespace bookorbit {

std::string beginUploadBody(const UploadTarget& target) {
  return R"({"deviceId":")" + target.deviceId + R"(","deviceModel":"CrossNext","pluginVersion":")" + target.firmware +
         R"(","books":[)";
}

UploadAnswer readUploadAnswer(const std::string& response) {
  if (response.starts_with(R"({"results":[{)")) return UploadAnswer::Accepted;
  if (response.starts_with(R"({"results":[],)") && response.find(R"([")") != std::string::npos)
    return UploadAnswer::NoMatch;
  return UploadAnswer::Invalid;
}

}  // namespace bookorbit
