#pragma once

#include <functional>
#include <memory>
#include <string>

#include "BookOrbitUpload.h"

class ClippingStore;
class Epub;

namespace bookorbit {

class Store;
using BookOpener = std::function<std::shared_ptr<Epub>()>;

UploadResult uploadHighlights(const ClippingStore& clippings, const std::string& documentHash,
                              const UploadTarget& target, const BookOpener& openBook, const UploadPost& post,
                              const std::function<bool()>& cancelled);

UploadResult syncHighlights(const Store& account, const ClippingStore& clippings, const std::string& documentHash,
                            const BookOpener& openBook, const std::function<bool()>& cancelled);

}  // namespace bookorbit
