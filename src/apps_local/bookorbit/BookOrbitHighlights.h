#pragma once

#include <functional>
#include <memory>
#include <string>

#include "BookOrbitUpload.h"

class ClippingStore;
class Epub;

namespace bookorbit {

class Connection;
class Store;
using BookOpener = std::function<std::shared_ptr<Epub>()>;

struct HighlightOptions {
  bool send = false;
  bool receive = false;
};

UploadResult exchangeHighlights(ClippingStore& clippings, const std::string& documentHash, const UploadTarget& target,
                                const HighlightOptions& options, const BookOpener& openBook, const Fetch& fetch,
                                const std::function<bool()>& cancelled);

UploadResult syncHighlights(const Store& account, Connection& connection, ClippingStore& clippings,
                            const std::string& documentHash, const BookOpener& openBook,
                            const std::function<bool()>& cancelled);

}  // namespace bookorbit
