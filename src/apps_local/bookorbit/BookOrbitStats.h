#pragma once

#include <functional>

#include "BookOrbitUpload.h"

namespace readingstats {
class Repository;
}

namespace bookorbit {

class Store;

UploadResult uploadSessions(readingstats::Repository& journal, const UploadTarget& target, const UploadPost& post,
                            const std::function<bool()>& cancelled);

UploadResult syncReadingStats(const Store& account, const std::function<bool()>& cancelled);

void forgetUploadedSessions();

}  // namespace bookorbit
