#include "DictionaryWordSelectActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "CrossPointSettings.h"
#include "DictionaryDefinitionActivity.h"
#include "apps_local/lookup/LookupLog.h"
#include "components/UITheme.h"

namespace {

constexpr unsigned long POPUP_DURATION_MS = 1500;

void indexBuildYield(void*) { vTaskDelay(1); }

}  // namespace

void DictionaryWordSelectActivity::onEnter() {
  Activity::onEnter();
  fontId = SETTINGS.getReaderFontId();
  if (!dictionaryOverride)
    std::snprintf(dictionaryName, sizeof(dictionaryName), "%s",
                  translate ? SETTINGS.translationDictionaryName : SETTINGS.dictionaryName);
  lookupPending = true;
}

void DictionaryWordSelectActivity::performLookup() {
  const auto showIndexing = [](void* context) {
    auto& self = *static_cast<DictionaryWordSelectActivity*>(context);
    {
      RenderLock lock;
      if (self.popup == Popup::Busy) return;
      self.popupMsg = StrId::STR_DICT_INDEXING;
      self.popup = Popup::Busy;
    }
    self.requestUpdate(true);
  };
  if (!dictOpenAttempted) {
    dictOpenAttempted = true;
    dictOpenOk = dict.open(dictionaryName);
    // needsIndex() opens and validates the .qidx sidecar, so ask it once per
    // open rather than once per word: the answer only changes when we build
    // the sidecar ourselves, which is handled below.
    dictNeedsIndex = dictOpenOk && dict.needsIndex();
  }
  bool ok = dictOpenOk;
  Dictionary::IndexResult indexResult = Dictionary::IndexResult::Ok;
  if (ok && dictNeedsIndex) {
    showIndexing(this);
    ok = dict.buildIndex(&indexBuildYield, nullptr, &indexResult);
    dictNeedsIndex = !ok;  // a successful build leaves the sidecar fresh; a failed one retries
  }

  std::string definition;
  std::string headword;
  Dictionary::LookupResult result = Dictionary::LookupResult::NotFound;
  const bool found = ok && lookupText.size() < DictionaryDefinitionActivity::MAX_QUERY_BYTES &&
                     dict.lookup(lookupText.c_str(), definition, headword, &result, showIndexing, this);

  const bool missing =
      !found && (ok ? result == Dictionary::LookupResult::NotFound : indexResult == Dictionary::IndexResult::Ok);
  if (missing) {
    headword = lookupText;
    definition = ok          ? tr(STR_DICT_NOT_FOUND)
                 : translate ? tr(STR_WORD_TRANSLATION_SETUP)
                             : tr(STR_WORD_DEFINITION_SETUP);
  }
  if (found || missing) {
    char preview[300];
    vocabulary::copy(preview, sizeof(preview), definition.c_str());
    const std::string nearby;
    onlinelookup::logLookup(translate ? "translate" : "dictionary",
                            {lookupText, source ? source->sentence : "", source ? source->book : "", "",
                             source ? source->chapter : "", nearby, position.percent},
                            found ? "ok" : "no match", {headword, preview});
    vocabulary::CaptureNotice notice;
    if (found && captureRequested && !source) {
      notice.attempted = true;
      notice.status = vocabulary::Capture::Failed;
    }
    auto activity = makeUniqueNoThrow<DictionaryDefinitionActivity>(
        renderer, mappedInput, std::move(headword), std::move(definition), found && dict.definitionsAreHtml(), notice);
    if (!activity) {
      LOG_ERR("DICT", "OOM: definition activity");
      RenderLock lock;
      popup = Popup::Error;
      popupMsg = StrId::STR_DICT_LOW_MEMORY;
      popupTime = millis();
      requestUpdate();
      return;
    }
    {
      RenderLock lock;
      popup = Popup::None;
      activity->showOverPage(std::move(page), fontId, marginLeft, marginTop, selection);
    }
    if (ok) activity->enableLookup(dict, lookupText);
    activity->offerOnline(lookupText, found, std::move(position));
    if (source) {
      source->purpose = translate ? vocabulary::Purpose::Language : vocabulary::Purpose::Vocabulary;
      if (!vocabulary::copy(source->surface, sizeof(source->surface), lookupText.c_str())) source->surface[0] = 0;
      activity->offerVocabulary(std::move(source), dictionaryName, sourceLanguage.c_str());
    }
    startActivityForResult(std::move(activity), [this](const ActivityResult&) { finish(); });
    return;
  }
  // A word that WAS found but couldn't be read is a real error — and we
  // distinguish decompression from a low-memory allocation from a generic
  // read error.
  RenderLock lock;
  popup = Popup::Error;
  if (!ok) {
    // An index build allocates a scan buffer, so it fails the same way lookups
    // do on a fragmented heap — name that rather than a generic error.
    popupMsg =
        indexResult == Dictionary::IndexResult::LowMemory ? StrId::STR_DICT_LOW_MEMORY : StrId::STR_DICT_READ_FAILED;
  } else {
    switch (result) {
      case Dictionary::LookupResult::Decompress:
        popupMsg = StrId::STR_DICT_DECOMPRESS_ERROR;
        break;
      case Dictionary::LookupResult::LowMemory:
        popupMsg = StrId::STR_DICT_LOW_MEMORY;
        break;
      default:
        popupMsg = StrId::STR_DICT_READ_FAILED;
        break;
    }
  }
  popupTime = millis();
  requestUpdate();
}

void DictionaryWordSelectActivity::loop() {
  if (lookupPending) {
    lookupPending = false;
    performLookup();
    return;
  }
  if (popup == Popup::Error) {
    if (millis() - popupTime >= POPUP_DURATION_MS) {
      ActivityResult res;
      res.isCancelled = true;
      setResult(std::move(res));
      finish();
    }
  }
}

void DictionaryWordSelectActivity::render(RenderLock&&) {
  if (popup == Popup::None) return;
  renderer.clearScreen();

  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  if (page) page->render(renderer, fontId, marginLeft, marginTop);
  scope.endScanAndPrewarm();
  if (page) page->render(renderer, fontId, marginLeft, marginTop);

  GUI.drawPopup(renderer, I18N.get(popupMsg));
}
