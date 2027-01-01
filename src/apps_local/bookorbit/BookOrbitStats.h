#pragma once

#include <cstdint>
#include <functional>

#include "BookOrbitUpload.h"

namespace readingstats {
class Repository;
struct Record;
}  // namespace readingstats

namespace bookorbit {

class Connection;
class Store;

UploadResult uploadSessions(readingstats::Repository& journal, const UploadTarget& target, const UploadPost& post,
                            const std::function<bool()>& cancelled, int64_t now, bool checkMissing = false);

UploadResult syncReadingStats(const Store& account, Connection& connection, const std::function<bool()>& cancelled,
                              bool checkMissing = false);

uint64_t uploadedThrough(readingstats::Repository& journal, readingstats::Record& scratch, uint64_t account);

void forgetUploadedSessions();

}  // namespace bookorbit
