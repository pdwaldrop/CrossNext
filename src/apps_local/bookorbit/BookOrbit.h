#pragma once

#include <KOReaderSyncClient.h>
#include <PersistableStore.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "BookOrbitPolicy.h"

class Epub;

namespace bookorbit {

enum class SyncTrigger : uint8_t { Sleep, Wake };

struct SyncCallbacks {
  std::function<bool()> cancelled;
  void (*showProgress)(void*, const Epub&);
  void* context;
};

class Store final : public PersistableStore<Store> {
 public:
  static const char* getFilePath() { return "/.crosspoint/bookorbit.json"; }
  static Store& get() { return getLoadedInstance(); }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);
  bool configured() const { return !url.empty() && !username.empty() && !password.empty(); }
  bool authenticated() const { return authenticationVerified && configured(); }
  bool setAuthenticated(bool verified);
  KOReaderEndpoint endpoint(const std::function<bool()>& cancelled = {}) const;
  uint64_t accountId() const;
  bool pullsStats() const { return pullStats && authenticated(); }
  bool syncsHighlights(bool hasQuotes) const { return pullHighlights || (syncHighlights && hasQuotes); }
  void setUrl(std::string value);
  bool setDownloadFolder(std::string value);
  std::string url;
  std::string username;
  std::string password;
  std::string downloadFolder;
  bool smartSync = false;
  bool syncOnSleep = false;
  bool syncOnWake = false;
  bool syncStats = false;
  bool syncHighlights = false;
  bool pullStats = false;
  bool pullHighlights = false;

 private:
  bool authenticationVerified = false;
};

ServerIdentity readServerIdentity(const Store& account, const std::function<bool()>& cancelled = {});
bool readBaseline(const std::string& document, Baseline& baseline);
void writeBaseline(const std::string& document, const ServerIdentity& identity, const Position& local,
                   const Position& remote, const LandingPage& landing = {});
bool savePositionOffer(const Epub& book, const Position& remote);
std::optional<float> takePositionOffer(const Epub& book);
KOReaderSyncClient::Error uploadAndConfirm(const KOReaderProgress& progress, const KOReaderEndpoint& endpoint,
                                           Position& confirmed, bool classifyMissingBook = false);

class SyncConnection {
 public:
  ~SyncConnection();
  bool connect(const SyncCallbacks& callbacks, const Epub& book);
  bool connect(const std::function<bool()>& cancelled, const std::function<void()>& joining);
  bool wasTried() const { return tried; }

 private:
  bool started = false;
  bool tried = false;
};

}  // namespace bookorbit
