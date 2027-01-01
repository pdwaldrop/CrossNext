#include "DictionaryDefinitionActivity.h"

#include <ChromeRegion.h>
#include <Epub/htmlEntities.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <I18n.h>
#include <I18nPackKeys.h>
#include <Logging.h>
#include <SdCardFontSystem.h>
#include <TrustedTime.h>
#include <Utf8.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "apps_local/lookup/LookupLog.h"
#include "apps_local/lookup/LookupSettings.h"
#include "apps_local/ui/PixelMenuTheme.h"
#include "apps_local/words/DictionaryHtml.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/WifiPowerSaveGuard.h"
#include "util/ButtonNavigator.h"
#include "util/DictHtmlPages.h"
#include "util/DictionaryLookupWord.h"
#include "util/HtmlToPlainText.h"

extern SdCardFontSystem sdFontSystem;

namespace {

// Longest measurable/drawable span. Wrapped lines stay under the screen width
// (far below this); only pathological unbreakable tokens are split at this cap.
constexpr size_t MAX_LINE_BYTES = 191;
constexpr float PLAIN_TEXT_LINE_SPACING = 1.2f;

// Styled-path ceiling: the laid-out Pages keep the whole definition resident
// (TextBlock arenas ≈ text + ~7 bytes/word plus per-line objects), roughly
// doubling the string's footprint while this activity is stacked over the
// reader and word-select. Bigger definitions take the span-based plain-text
// path, which holds no per-page copies.
constexpr size_t MAX_STYLED_HTML_BYTES = 16 * 1024;

int dictionaryFont(const GfxRenderer& renderer, const char* text, const bool styled) {
  const int preferred = SETTINGS.getReaderFontId();
  static constexpr int SIZES[] = {12, 14, 16, 18};
  static constexpr int IDS[] = {NOTOSERIF_12_FONT_ID, NOTOSERIF_14_FONT_ID, NOTOSERIF_16_FONT_ID, NOTOSERIF_18_FONT_ID};
  size_t nearest = 0;
  for (size_t n = 1; n < std::size(SIZES); ++n)
    if (std::abs(SIZES[n] - int(SETTINGS.fontPointSize)) < std::abs(SIZES[nearest] - int(SETTINGS.fontPointSize)))
      nearest = n;
  const int fallback = IDS[nearest];
  if (preferred == fallback) return preferred;
  const auto& fonts = renderer.getFontMap();
  const auto primary = fonts.find(preferred), alternate = fonts.find(fallback);
  if (primary == fonts.end() || alternate == fonts.end()) return preferred;
  const auto* cursor = reinterpret_cast<const uint8_t*>(text);
  bool suppliesMissing = false;
  uint32_t cp;
  while ((cp = utf8NextCodepoint(&cursor))) {
    if (styled && cp == '&') {
      const auto* entity = cursor - 1;
      size_t length = 1;
      while (length < 32 && entity[length] && entity[length] != ';') ++length;
      if (length < 32 && entity[length] == ';') {
        if (const char* decoded = lookupHtmlEntity(reinterpret_cast<const char*>(entity), length + 1)) {
          const auto* value = reinterpret_cast<const uint8_t*>(decoded);
          cp = utf8NextCodepoint(&value);
          cursor = entity + length + 1;
        } else if (entity[1] == '#') {
          size_t n = 2;
          uint32_t base = 10, value = 0;
          if (entity[n] == 'x' || entity[n] == 'X') {
            base = 16;
            ++n;
          }
          const size_t firstDigit = n;
          for (; n < length; ++n) {
            const uint8_t c = entity[n];
            const uint32_t digit = c >= '0' && c <= '9'                 ? c - '0'
                                   : base == 16 && c >= 'a' && c <= 'f' ? c - 'a' + 10
                                   : base == 16 && c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                                        : base;
            if (digit >= base || value > (0x10FFFF - digit) / base) break;
            value = value * base + digit;
          }
          if (n == length && n > firstDigit && value && !(value >= 0xD800 && value <= 0xDFFF)) {
            cp = value;
            cursor = entity + length + 1;
          }
        }
      }
    }
    if (cp < 0x80) continue;
    for (uint8_t style = 0; style < (styled ? 4 : 1); ++style) {
      const auto role = static_cast<EpdFontFamily::Style>(style);
      const bool original = primary->second.hasCodepoint(cp, role);
      const bool replacement = alternate->second.hasCodepoint(cp, role);
      if (original && !replacement) return preferred;
      suppliesMissing |= !original && replacement;
    }
  }
  return suppliesMissing ? fallback : preferred;
}

}  // namespace

void DictionaryDefinitionActivity::offerVocabulary(std::unique_ptr<vocabulary::Context> value, const char* dictionary,
                                                   const char* language) {
  source = std::move(value);
  vocabulary::copy(dictionaryName, sizeof(dictionaryName), dictionary);
  vocabulary::copy(sourceLanguage, sizeof(sourceLanguage), language);
}

void DictionaryDefinitionActivity::showOverPage(std::unique_ptr<Page> page, int font, int x, int y,
                                                std::vector<freeink::ui::Rect> selected) {
  readingPage = std::move(page);
  readingFont = font;
  readingX = x;
  readingY = y;
  readingOrientation = renderer.getOrientation();
  selectedLines = std::move(selected);
}

void DictionaryDefinitionActivity::onEnter() {
  sdFontSystem.ensureBundledFonts(renderer);
  Activity::onEnter();
  resetUi();
  app.setScreen(&DictionaryDefinitionActivity::noticeScreen, this);
  setEdgeBackEnabled(true);
  for (auto action : {dictionaryui::Back, dictionaryui::Save, dictionaryui::Previous, dictionaryui::Next,
                      dictionaryui::Close, dictionaryui::Online}) {
    app.on(
        action,
        [](const freeink::ui::ActionEvent& event, void* p) {
          auto& self = *static_cast<DictionaryDefinitionActivity*>(p);
          self.app.clearTapFlash();
          switch (event.action) {
            case dictionaryui::Back:
              self.goBack();
              break;
            case dictionaryui::Close:
              self.finish();
              break;
            case dictionaryui::Save:
              if (self.captureNotice.token.valid)
                self.undoPending = true;
              else if (self.source)
                self.savePending = true;
              break;
            case dictionaryui::Previous:
              self.turnPage(-1);
              break;
            case dictionaryui::Next:
              self.turnPage(1);
              break;
            case dictionaryui::Online:
              self.navigation = event.value == dictionaryui::Explain ? Navigation::Explain : Navigation::Wikipedia;
              break;
          }
        },
        this);
  }
  if (app.handlerOverflowed()) LOG_ERR("DICT", "Too many panel actions");
  noticeAt = millis();
  noticeBrief = captureNotice.attempted;
  prepareDefinition();
  requestUpdate();
}

void DictionaryDefinitionActivity::prepareDefinition() {
  const HalMemory::PreferPsram external;
  pages.clear();
  lines.clear();
  currentPage = 0;
  totalPages = 1;
  // Normalize StarDict multi-type separators so the wrap loop and the
  // C-string font APIs below both see the whole definition.
  std::replace(definition.begin(), definition.end(), '\0', '\n');
  if (htmlDefinition) vocabulary::prepareDictionaryHtml(definition);
  baseForm.clear();
  if (lookupDictionary && (view == View::Definition || view == View::Recursed)) baseForm = lookupDictionary->baseForm();
  if (baseForm.size() >= MAX_QUERY_BYTES) baseForm.clear();
  if (!baseForm.empty()) {
    char line[MAX_QUERY_BYTES + 96];
    snprintf(line, sizeof(line), tr(STR_DICT_FORM_OF), (htmlDefinition ? "<u>" + baseForm + "</u>" : baseForm).c_str());
    definition.insert(0, htmlDefinition ? "<p>" + std::string(line) + "</p>" : std::string(line) + "\n\n");
  }
  definitionFontId = dictionaryFont(renderer, definition.c_str(), htmlDefinition);
  if (definitionFontId != SETTINGS.getReaderFontId()) LOG_INF("DICT", "Using Noto Serif for missing dictionary glyphs");
  const char* plainTextReason = nullptr;
  if (!htmlDefinition) {
    plainTextReason = "dictionary format is not HTML";
  } else if (definition.size() > MAX_STYLED_HTML_BYTES) {
    plainTextReason = "HTML exceeds 16 KiB limit";
  } else if (!layoutHtmlPages()) {
    plainTextReason = "HTML layout failed; see DHTML/EHP error";
  }
  if (plainTextReason) {
    LOG_INF("DICT", "Plain-text definition: %s (bytes=%u)", plainTextReason, static_cast<unsigned>(definition.size()));
    if (htmlDefinition) definition = htmlToPlainText(definition);
    wrapText();
  } else {
    LOG_INF("DICT", "Styled definition: %u pages (internal heap low %u)", static_cast<unsigned>(pages.size()),
            ESP.getMinFreeHeap());
  }
}

void DictionaryDefinitionActivity::onExit() {
  Activity::onExit();
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
}

DictionaryDefinitionActivity::BodyArea DictionaryDefinitionActivity::bodyArea() const {
  const auto body = screenLayout().body;
  return {body.x, body.y, body.width, body.height};
}

dictionaryui::Layout DictionaryDefinitionActivity::screenLayout() const {
  if (!readingPage) return dictionaryui::layout(uiTarget.deviceContext(), lookupDictionary != nullptr);
  freeink::ui::Rect selected{};
  if (!selectedLines.empty()) {
    selected = selectedLines.front();
    selected.height = static_cast<int16_t>(selectedLines.back().bottom() - selected.y);
  }
  return dictionaryui::overlayLayout(uiTarget.deviceContext(), selected);
}

// Styled path: lay the HTML definition out through the EPUB chapter parser
// into reader-identical Pages. Retain the bounded original for an explicit
// vocabulary save; failures leave it available for the plain-text path.
bool DictionaryDefinitionActivity::layoutHtmlPages() {
  const BodyArea body = bodyArea();
  if (body.width <= 0 || body.height <= 0) {
    LOG_ERR("DHTML", "Invalid definition viewport: %dx%d", body.width, body.height);
    return false;
  }
  if (!buildDictionaryHtmlPages(renderer, definitionFontId, definition, static_cast<uint16_t>(body.width),
                                static_cast<uint16_t>(body.height), pages)) {
    return false;
  }
  // Keep the bounded original text until the user chooses Save. Styled pages
  // are at most 16 KiB; the lookup source is moved into this viewer.
  totalPages = static_cast<int>(pages.size());
  currentPage = 0;
  return true;
}

int DictionaryDefinitionActivity::measureSpan(const int fontId, const char* text, size_t len) const {
  char buf[MAX_LINE_BYTES + 1];
  len = std::min(len, MAX_LINE_BYTES);
  memcpy(buf, text, len);
  buf[len] = '\0';
  return renderer.getTextAdvanceX(fontId, buf, EpdFontFamily::REGULAR);
}

// Greedy word-wrap of `definition` into byte spans. '\n' breaks lines (blank
// lines survive as paragraph spacing; NULs from multi-type StarDict entries
// were normalized to newlines in onEnter); '\r' is dropped by treating it as
// a space at a token edge.
void DictionaryDefinitionActivity::wrapText() {
  lines.clear();
  lines.reserve(definition.size() / 32 + 8);

  const int fontId = definitionFontId;
  // SD-card fonts: merge every definition codepoint into the persistent
  // advance table up front. Otherwise each unseen codepoint measured below
  // falls back to an on-demand glyph load from SD (8-slot overflow ring).
  renderer.ensureSdCardFontReady(fontId, definition.c_str(), 0x01 /* REGULAR */);

  const BodyArea body = bodyArea();
  const int maxWidth = body.width;
  const int spaceWidth = renderer.getSpaceWidth(fontId, EpdFontFamily::REGULAR);
  const int lineHeight = renderer.getLineHeight(fontId, PLAIN_TEXT_LINE_SPACING);
  linesPerPage = std::max(1, body.height / lineHeight);

  const char* text = definition.c_str();
  const uint32_t n = static_cast<uint32_t>(definition.size());
  uint32_t lineStart = 0;
  uint32_t lineEnd = 0;  // one past the last token byte on the current line
  int lineWidth = 0;

  const auto flushLine = [&](uint32_t nextStart) {
    lines.push_back({lineStart, static_cast<uint16_t>(lineEnd - lineStart)});
    lineStart = nextStart;
    lineEnd = nextStart;
    lineWidth = 0;
  };

  uint32_t i = 0;
  while (i < n) {
    const char c = text[i];
    if (c == '\n' || c == '\0') {
      if (lineEnd > lineStart || (!lines.empty() && lines.back().len != 0))
        flushLine(i + 1);
      else
        lineStart = lineEnd = i + 1;
      i++;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r') {
      i++;
      continue;
    }

    // Token: run of non-whitespace bytes, capped at the measure buffer.
    const uint32_t tokenStart = i;
    while (i < n && text[i] != ' ' && text[i] != '\t' && text[i] != '\r' && text[i] != '\n' && text[i] != '\0' &&
           i - tokenStart < MAX_LINE_BYTES) {
      i++;
    }
    // If the byte cap cut the token mid-UTF-8-sequence, back off to the last
    // complete codepoint so measure/draw never see a partial sequence. A
    // natural stop lands on whitespace or the terminating NUL, never on a
    // continuation byte, so this is a no-op there.
    while (i - tokenStart > 1 && (text[i] & 0xC0) == 0x80) i--;
    const uint32_t tokenLen = i - tokenStart;
    const int tokenWidth = measureSpan(fontId, text + tokenStart, tokenLen);

    if (lineEnd == lineStart) {
      lineStart = tokenStart;
      lineEnd = tokenStart + tokenLen;
      lineWidth = tokenWidth;
    } else if (lineWidth + spaceWidth + tokenWidth <= maxWidth &&
               tokenStart + tokenLen - lineStart <= UINT16_MAX) {  // span len must fit Line::len
      lineEnd = tokenStart + tokenLen;
      lineWidth += spaceWidth + tokenWidth;
    } else {
      flushLine(tokenStart);
      lineEnd = tokenStart + tokenLen;
      lineWidth = tokenWidth;
    }

    // An unbreakable token wider than the screen is now alone on the line
    // (any previous content was flushed above): split it at the widest
    // fitting UTF-8 boundary and carry the remainder forward.
    while (lineWidth > maxWidth && lineEnd - lineStart > 1) {
      const uint32_t len = lineEnd - lineStart;
      uint32_t lastFit = 0;
      for (uint32_t f = 1; f <= len; f++) {
        if (f == len || (text[lineStart + f] & 0xC0) != 0x80) {  // codepoint boundary
          if (measureSpan(fontId, text + lineStart, f) > maxWidth) break;
          lastFit = f;
        }
      }
      if (lastFit == 0) {
        // Even a single over-wide glyph must make progress; consume its whole
        // UTF-8 sequence rather than splitting it into invalid fragments.
        lastFit = 1;
        while (lastFit < len && (text[lineStart + lastFit] & 0xC0) == 0x80) lastFit++;
      }
      const uint32_t rest = lineStart + lastFit;
      lineEnd = rest;
      flushLine(rest);
      lineEnd = rest + (len - lastFit);
      lineWidth = measureSpan(fontId, text + lineStart, lineEnd - lineStart);
    }
  }
  if (lineEnd > lineStart) flushLine(n);

  // Trim trailing blank lines so the last page is not empty padding.
  while (!lines.empty() && lines.back().len == 0) lines.pop_back();

  totalPages = std::max(1, (static_cast<int>(lines.size()) + linesPerPage - 1) / linesPerPage);
  currentPage = 0;
}

void DictionaryDefinitionActivity::loop() {
  if (readingPage && readingOrientation != renderer.getOrientation()) {
    finish();
    return;
  }
  if (navigation == Navigation::Wikipedia || navigation == Navigation::Explain) {
    lookUpOnline(navigation == Navigation::Explain);
    return;
  }
  if (navigation != Navigation::None) {
    navigateDefinition();
    return;
  }
  if (actionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  int heldX = 0, heldY = 0;
  // Waiting out a refresh here would miss a button pressed during it.
  if (RenderLock::peek() && !gpio.wasAnyPressed() && !gpio.wasAnyReleased() && !mappedInput.wasScreenTouchReleased() &&
      !mappedInput.isScreenTouchHeld(heldX, heldY)) {
    return;
  }
  RenderLock lock;
  const auto routed = routeTouch(mappedInput);
  if (!mappedInput.hasTouch() && (canUseWikipedia() || canExplain()) &&
      mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    std::vector<std::string> labels;
    std::array<Navigation, 3> actions{};
    const auto offer = [&](const char* label, const Navigation action) {
      actions[labels.size()] = action;
      labels.emplace_back(label);
    };
    if (const char* save = saveLabel()) offer(save, Navigation::None);
    if (canUseWikipedia()) offer(tr(STR_WIKIPEDIA), Navigation::Wikipedia);
    if (canExplain()) offer(tr(STR_EXPLAIN), Navigation::Explain);
    actionPopup.show(StrId::STR_SELECT, std::move(labels), 0, [this, actions](const int index) {
      navigation = actions[index];
      if (navigation == Navigation::None) (captureNotice.token.valid ? undoPending : savePending) = true;
    });
    requestUpdate();
    return;
  }
  if (view == View::Definition && (source || captureNotice.attempted)) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (captureNotice.token.valid)
        undoPending = true;
      else if (source)
        savePending = true;
    }
    if (savePending) {
      savePending = false;
      captureNotice = vocabulary::saveLookup(*source, source->surface, headword.c_str(), definition,
                                             htmlDefinition && !pages.empty(), dictionaryName, sourceLanguage);
      noticeAt = millis();
      noticeBrief = true;
      undone = false;
      resetUi();
      requestUpdate();
      return;
    }
    if (undoPending) {
      undoPending = false;
      undone = vocabulary::undoLookup(captureNotice.token);
      if (!undone) captureNotice.status = vocabulary::Capture::Failed;
      noticeAt = millis();
      noticeBrief = true;
      resetUi();
      requestUpdate();
      return;
    }
    if (noticeBrief && millis() - noticeAt > 5000) {
      noticeBrief = false;
      requestUpdate();
    }
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    goBack();
    return;
  }

  if (lookupMessageVisible && millis() - lookupMessageAt >= 1500) {
    lookupMessageVisible = false;
    requestUpdate();
  }
  if (lookupDictionary && view != View::Missing && routingReady() && mappedInput.wasScreenLongPress(heldX, heldY)) {
    pendingWord = wordAt(heldX, heldY);
    if (!pendingWord.empty()) {
      navigation = Navigation::Lookup;
      return;
    }
  }
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left) {
    turnPage(1);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Right) {
    turnPage(-1);
    return;
  }
  const auto& touch = routed.snap;
  if (!routed && touch.touchReleased && touch.touchX >= 0 && touch.touchY >= 0) {
    const auto area = screenLayout();
    if (readingPage && !area.panel.contains(touch.touchX, touch.touchY)) {
      finish();
      return;
    }
    if (area.body.contains(touch.touchX, touch.touchY)) {
      if (currentPage == 0 && !baseForm.empty() &&
          touch.touchY < area.body.y + renderer.getLineHeight(definitionFontId)) {
        pendingWord = baseForm;
        navigation = Navigation::Lookup;
        return;
      }
      turnPage(touch.touchX < area.body.x + area.body.width / 3 ? -1 : 1);
      return;
    }
  }
  ButtonNavigator::onNextPress([this] { turnPage(1); });
  ButtonNavigator::onPreviousPress([this] { turnPage(-1); });
}

// Draws the current page: a styled Page when the HTML layout succeeded,
// otherwise the wrapped line spans (copied into a stack buffer for NUL
// termination). Called twice per render: once in font-cache scan mode, once
// for the real paint.
void DictionaryDefinitionActivity::drawBody(const int fontId, const int x, const int startY) const {
  if (!pages.empty()) {
    pages[currentPage]->render(renderer, fontId, x, startY);
    return;
  }
  const int lineHeight = renderer.getLineHeight(fontId, PLAIN_TEXT_LINE_SPACING);
  char buf[MAX_LINE_BYTES + 1];
  const int firstLine = currentPage * linesPerPage;
  const int lastLine = std::min(firstLine + linesPerPage, static_cast<int>(lines.size()));
  for (int i = firstLine; i < lastLine; i++) {
    if (lines[i].len == 0) continue;
    const size_t len = std::min(static_cast<size_t>(lines[i].len), MAX_LINE_BYTES);
    memcpy(buf, definition.c_str() + lines[i].start, len);
    buf[len] = '\0';
    renderer.drawText(fontId, x, startY + (i - firstLine) * lineHeight, buf);
  }
}

void DictionaryDefinitionActivity::render(RenderLock&&) {
  if (readingPage && readingOrientation != renderer.getOrientation()) return;
  renderer.clearScreen();

  // Body: two-pass draw inside a prewarm scope (same pattern as the reader's
  // renderContents) so SD-card font glyphs load from SD in one batch instead
  // of one on-demand overflow read per character on every page turn.
  const int fontId = definitionFontId;
  const BodyArea body = bodyArea();
  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  if (readingPage) readingPage->render(renderer, readingFont, readingX, readingY);
  drawBody(fontId, body.x, body.y);  // scan pass: records codepoints only
  scope.endScanAndPrewarm();
  if (readingPage) {
    readingPage->render(renderer, readingFont, readingX, readingY);
    for (const auto& line : selectedLines) renderer.drawRect(line.x - 1, line.y, line.width + 2, line.height);
    renderUi();
    const auto clip = renderer.getClipRect();
    renderer.setClipRect(body.x, body.y, body.width, body.height);
    drawBody(fontId, body.x, body.y);
    renderer.setClipRect(clip[0], clip[1], clip[2], clip[3]);
  } else {
    drawBody(fontId, body.x, body.y);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), saveLabel() ? saveLabel() : "",
                                              (currentPage > 0 ? "<" : ""), (currentPage + 1 < totalPages ? ">" : ""));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderUi();
  }
  if (actionPopup.processRender(renderer, mappedInput)) return;
  if (lookupMessageVisible) {
    GUI.drawPopup(renderer, I18N.get(lookupMessage));
    return;
  }
  if (view == View::Definition && noticeBrief && captureNotice.attempted) {
    const bool failed =
        captureNotice.status == vocabulary::Capture::Failed || captureNotice.status == vocabulary::Capture::Rejected;
    GUI.drawPopup(renderer, undone ? tr(STR_WORDS_UNDONE) : failed ? tr(STR_WORDS_NOT_SAVED) : tr(STR_WORDS_SAVED));
    return;
  }
  renderer.displayBuffer();
}

void DictionaryDefinitionActivity::turnPage(const int delta) {
  if (!routingReady()) return;
  const int next = std::clamp(currentPage + delta, 0, totalPages - 1);
  if (next == currentPage) return;
  currentPage = next;
  requestUpdate();
}

void DictionaryDefinitionActivity::noticeScreen(UiScreen& screen, void* p) {
  auto& self = *static_cast<DictionaryDefinitionActivity*>(p);
  pixelui::FontScope fonts(self.uiTarget, self.renderer, I18N.getLanguage() != Language::EN);
  dictionaryui::Model model;
  model.word = self.headword.c_str();
  model.page = self.currentPage + 1;
  model.pages = self.totalPages;
  model.lookup = self.lookupDictionary != nullptr;
  model.saveLabel = self.saveLabel();
  if (self.view == View::Online)
    model.source = self.onlineSource == dictionaryui::Explain ? "Gemini" : tr(STR_WIKIPEDIA);
  if (self.mappedInput.hasTouch()) {
    model.onlineSource = self.onlineSource;
    model.wikipediaLabel = self.canUseWikipedia() ? tr(STR_WIKIPEDIA) : nullptr;
    model.explainLabel = self.canExplain() ? tr(STR_EXPLAIN) : nullptr;
  }
  if (self.readingPage) {
    model.rounded = ::chrome::lightHeader;
    dictionaryui::buildOverlay(screen, self.screenLayout(), model, self.chrome);
  } else {
    dictionaryui::build(screen, model, self.chrome);
  }
}

void DictionaryDefinitionActivity::enableLookup(Dictionary& dictionary, const std::string& query) {
  lookupDictionary = &dictionary;
  if (query.size() >= sizeof(currentQuery)) return;
  memcpy(currentQuery, query.c_str(), query.size() + 1);
}

void DictionaryDefinitionActivity::offerOnline(std::string text, const bool defined,
                                               onlinelookup::ReadingPosition reached) {
  selection = std::move(text);
  position = std::move(reached);
  hasDefinition = defined;
  if (defined) return;
  view = View::Missing;
  if (definition.empty()) {
    definition = tr(STR_DICT_NOT_IN_DICTIONARY);
    if (canUseWikipedia() || canExplain())
      definition.append(" ").append(!canExplain()       ? tr(STR_DICT_TRY_WIKIPEDIA)
                                    : canUseWikipedia() ? tr(STR_DICT_TRY_ONLINE)
                                                        : tr(STR_DICT_TRY_EXPLAIN));
  }
  missingText = definition;
}

bool DictionaryDefinitionActivity::canUseWikipedia() const {
  constexpr size_t MAX_TITLE_BYTES = 100;
  return view != View::Recursed && !selection.empty() && selection.size() <= MAX_TITLE_BYTES;
}

bool DictionaryDefinitionActivity::canExplain() const {
  return view != View::Recursed && !selection.empty() && !onlinelookup::Settings::get().key.empty();
}

const char* DictionaryDefinitionActivity::saveLabel() const {
  if (view != View::Definition) return nullptr;
  return captureNotice.token.valid ? tr(STR_WORDS_UNDO) : source ? tr(STR_WORD_SAVE) : nullptr;
}

void DictionaryDefinitionActivity::lookUpOnline(const bool explain) {
  navigation = Navigation::None;
  if (!answers[explain].text.empty()) {
    RenderLock lock;
    showAnswer(explain);
    return;
  }
  {
    RenderLock lock;
    showLookupMessage(StrId::STR_DICT_LOOKING_UP);
  }
  requestUpdateAndWait();

  bool stop = false;
  auto polled = millis();
  const auto cancelled = [&] {
    if (stop || millis() - polled < 50) return stop;
    polled = millis();
    mappedInput.update(true);
    int x, y;
    stop = mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasScreenTapped(x, y) ||
           mappedInput.wasHomeGesture();
    return stop;
  };
  using onlinelookup::Status;
  onlinelookup::Answer answer;
  StrId message = StrId::STR_WIFI_CONN_FAILED;
  bool ok = false, noArticle = false;
  if (wifi.connect(cancelled, {})) {
    WifiPowerSaveGuard awake;
    const auto send = onlinelookup::httpTransport(cancelled, explain ? 20000 : 8000);
    const auto& settings = onlinelookup::Settings::get();
    auto status = Status::Failed;
    std::string nearby;
    const bool model = !settings.key.empty();
    if (model && position.nearby) {
      const HalMemory::PreferPsram external;
      nearby = position.nearby();
    }
    const onlinelookup::Passage passage{selection,
                                        source ? source->sentence : "",
                                        source ? source->book : "",
                                        source ? source->author : "",
                                        source ? source->chapter : "",
                                        nearby,
                                        position.percent};
    if (model && !trustedtime::trustedNow()) trustedtime::syncNow(5000);
    if (explain) {
      status = onlinelookup::explain(send, passage, I18N.getLanguageName(I18N.getLanguage()), settings.key,
                                     settings.model, answer);
      onlinelookup::logLookup("explain", passage, onlinelookup::statusName(status), answer);
    } else {
      std::string named;
      status = onlinelookup::wikipedia(send, passage, LANGUAGE_TAGS[static_cast<int>(I18N.getLanguage())], settings.key,
                                       settings.model, answer, named);
      onlinelookup::logLookup("wikipedia", passage, onlinelookup::statusName(status), answer, named);
      noArticle = status == Status::OnlyBook || status == Status::NotFound;
      if (noArticle)
        answer = {selection, status == Status::OnlyBook ? tr(STR_WIKIPEDIA_ONLY_BOOK) : tr(STR_WIKIPEDIA_NO_MATCH)};
    }
    ok = noArticle || status == Status::Ok;
    message = status == Status::KeyRejected    ? StrId::STR_AI_KEY_REJECTED
              : status == Status::ModelMissing ? StrId::STR_AI_MODEL_MISSING
              : status == Status::Busy         ? StrId::STR_LOOKUP_BUSY
              : status == Status::LowMemory    ? StrId::STR_DICT_LOW_MEMORY
                                               : StrId::STR_LOOKUP_FAILED;
  }

  RenderLock lock;
  lookupMessageVisible = false;
  requestUpdate();
  if (stop) return;
  if (!ok) {
    showLookupMessage(message);
    return;
  }
  {
    const HalMemory::PreferPsram external;
    answers[explain] = {answer.title.c_str(), answer.text.c_str()};
  }
  showAnswer(explain);
}

void DictionaryDefinitionActivity::showAnswer(const bool explain) {
  if (view == View::Definition) {
    auto& previous = history[historyDepth++];
    memcpy(previous.query, currentQuery, sizeof(currentQuery));
    previous.page = currentPage;
  }
  view = View::Online;
  headword = answers[explain].title;
  definition = answers[explain].text;
  onlineSource = explain ? dictionaryui::Explain : dictionaryui::Wikipedia;
  htmlDefinition = false;
  noticeBrief = false;
  lookupMessageVisible = false;
  prepareDefinition();
  resetUi();
  requestUpdate();
}

void DictionaryDefinitionActivity::goBack() {
  if (historyDepth || (!hasDefinition && view != View::Missing))
    navigation = Navigation::Back;
  else
    finish();
}

void DictionaryDefinitionActivity::showMissing() {
  RenderLock lock;
  view = View::Missing;
  headword = selection;
  definition = missingText;
  htmlDefinition = false;
  prepareDefinition();
  resetUi();
  requestUpdate();
}

void DictionaryDefinitionActivity::showLookupMessage(const StrId message) {
  lookupMessage = message;
  lookupMessageAt = millis();
  lookupMessageVisible = true;
  requestUpdate();
}

std::string DictionaryDefinitionActivity::wordAt(const int x, const int y) const {
  const auto body = bodyArea();
  if (x < body.x || x >= body.x + body.width || y < body.y || y >= body.y + body.height) return {};
  if (!pages.empty()) {
    for (const auto& element : pages[currentPage]->elements) {
      if (element->getTag() != TAG_PageLine) continue;
      const auto& line = static_cast<const PageLine&>(*element);
      const auto* block = line.getBlock();
      if (!block || !block->valid()) continue;
      for (uint16_t i = 0; i < block->wordCount(); ++i) {
        const auto geometry = block->wordGeometry(renderer, definitionFontId, i);
        const int left = body.x + line.xPos + block->wordXpos(i) + block->wordXOffset(i);
        const int top = body.y + line.yPos + geometry.y;
        if (x >= left && x < left + geometry.width && y >= top && y < top + geometry.height) {
          const auto range = block->wordSourceRange(i);
          const dictionaryLookup::Fragment hit{block->wordText(i), range.start, range.end,
                                               block->wordHasDiscretionaryHyphen(i), block->wordStartsParagraph(i)};
          const auto word = dictionaryLookup::joinWord(
              hit, this, [](const void* context, const uint32_t boundary, const bool previous) {
                const auto& self = *static_cast<const DictionaryDefinitionActivity*>(context);
                for (const auto& page : self.pages) {
                  for (const auto& item : page->elements) {
                    if (item->getTag() != TAG_PageLine) continue;
                    const auto* candidate = static_cast<const PageLine&>(*item).getBlock();
                    if (!candidate || !candidate->valid()) continue;
                    for (uint16_t n = 0; n < candidate->wordCount(); ++n) {
                      const auto source = candidate->wordSourceRange(n);
                      if (source.start == UINT32_MAX || source.end <= source.start) continue;
                      if ((previous ? source.end : source.start) == boundary)
                        return dictionaryLookup::Fragment{candidate->wordText(n), source.start, source.end,
                                                          candidate->wordHasDiscretionaryHyphen(n),
                                                          candidate->wordStartsParagraph(n)};
                    }
                  }
                }
                return dictionaryLookup::Fragment{};
              });
          return Dictionary::cleanWord(word.c_str());
        }
      }
    }
    return {};
  }
  const int lineHeight = renderer.getLineHeight(definitionFontId, PLAIN_TEXT_LINE_SPACING);
  const size_t n = currentPage * linesPerPage + (y - body.y) / std::max(1, lineHeight);
  if (n >= lines.size()) return {};
  const auto& line = lines[n];
  const char* text = definition.c_str() + line.start;
  size_t start = 0;
  while (start < line.len) {
    while (start < line.len && static_cast<uint8_t>(text[start]) <= ' ') ++start;
    size_t end = start;
    while (end < line.len && static_cast<uint8_t>(text[end]) > ' ') ++end;
    if (end == start) break;
    const int left = body.x + measureSpan(definitionFontId, text, start);
    const int right = body.x + measureSpan(definitionFontId, text, end);
    if (x >= left && x < right) {
      const auto word = dictionaryLookup::plainWord(definition, line.start + start);
      return Dictionary::cleanWord(word.c_str());
    }
    start = end;
  }
  return {};
}

void DictionaryDefinitionActivity::navigateDefinition() {
  const bool back = navigation == Navigation::Back;
  navigation = Navigation::None;
  if (back && historyDepth == 0 && !hasDefinition) {
    showMissing();
    return;
  }
  if (!lookupDictionary || (back && historyDepth == 0)) return;
  const bool push = !back && (view == View::Definition || view == View::Recursed);
  if (push && historyDepth == history.size()) {
    RenderLock lock;
    showLookupMessage(StrId::STR_DICT_HISTORY_FULL);
    return;
  }
  const char* query = back ? history[historyDepth - 1].query : pendingWord.c_str();
  if (!*query || strlen(query) >= sizeof(currentQuery)) return;
  std::string nextText, nextHeadword;
  Dictionary::LookupResult status = Dictionary::LookupResult::NotFound;
  const auto showIndexing = [](void* context) {
    auto& self = *static_cast<DictionaryDefinitionActivity*>(context);
    {
      RenderLock lock;
      self.showLookupMessage(StrId::STR_DICT_INDEXING);
    }
    self.requestUpdate(true);
  };
  const bool found = lookupDictionary->lookup(query, nextText, nextHeadword, &status, showIndexing, this);
  RenderLock lock;
  if (!found) {
    StrId message = StrId::STR_DICT_NOT_FOUND;
    switch (status) {
      case Dictionary::LookupResult::Found:
        break;
      case Dictionary::LookupResult::NotFound:
        break;
      case Dictionary::LookupResult::LowMemory:
        message = StrId::STR_DICT_LOW_MEMORY;
        break;
      case Dictionary::LookupResult::Decompress:
        message = StrId::STR_DICT_DECOMPRESS_ERROR;
        break;
      case Dictionary::LookupResult::ReadError:
        message = StrId::STR_DICT_READ_FAILED;
        break;
    }
    showLookupMessage(message);
    return;
  }
  const int restoredPage = back ? history[historyDepth - 1].page : 0;
  if (push) {
    auto& previous = history[historyDepth++];
    memcpy(previous.query, currentQuery, sizeof(currentQuery));
    previous.page = currentPage;
  }
  if (!back) {
    memcpy(currentQuery, pendingWord.c_str(), pendingWord.size() + 1);
  } else {
    --historyDepth;
    memcpy(currentQuery, history[historyDepth].query, sizeof(currentQuery));
  }
  view = hasDefinition && historyDepth == 0 ? View::Definition : View::Recursed;
  definition = std::move(nextText);
  headword = std::move(nextHeadword);
  htmlDefinition = lookupDictionary->definitionsAreHtml();
  lookupMessageVisible = false;
  noticeBrief = false;
  prepareDefinition();
  currentPage = std::clamp(restoredPage, 0, totalPages - 1);
  resetUi();
  requestUpdate();
}
