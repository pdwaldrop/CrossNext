#include "AiSettingsActivity.h"

#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include "../ui/PixelMenu.h"
#include "../ui/PixelMenuTheme.h"
#include "../ui/SettingsMenuStyle.h"
#include "LookupSettings.h"
#include "MappedInputManager.h"
#include "activities/RenderLock.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"

AiSettingsActivity::AiSettingsActivity(GfxRenderer& renderer, MappedInputManager& input)
    : UiListActivity("AiSettings", renderer, input, false, true) {
  rows[0].label = tr(STR_AI_KEY);
  rows[1].label = tr(STR_AI_MODEL);
  rows[1].actionValue = 1;
}

const char* AiSettingsActivity::headerTitle() const { return tr(STR_AI_EXPLAIN); }

void AiSettingsActivity::activateIndex(const int index) {
  app.clearTapFlash();
  const auto& settings = onlinelookup::Settings::get();
  auto entry = makeUniqueNoThrow<KeyboardEntryActivity>(
      renderer, mappedInput, rows[index].label, index ? settings.model : settings.key,
      index ? onlinelookup::Settings::MAX_MODEL : onlinelookup::Settings::MAX_KEY,
      index ? InputType::Text : InputType::Password);
  if (!entry) {
    LOG_ERR("LOOKUP", "OOM: settings keyboard");
    return;
  }
  if (!index) entry->setPasswordVisible(true);
  startActivityForResult(std::move(entry), [this, index](const ActivityResult& result) {
    if (result.isCancelled) return;
    const auto& text = std::get<KeyboardResult>(result.data).text;
    auto& settings = onlinelookup::Settings::get();
    {
      RenderLock lock(*this);
      if (index)
        settings.update(settings.key, text);
      else
        settings.update(text, settings.model);
    }
    requestUpdate();
  });
}

void AiSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& settings = onlinelookup::Settings::get();
  pixelui::FontScope fonts(uiTarget, renderer, I18N.getLanguage() != Language::EN);
  useCompactSettingsRows();
  pixelui::begin(screen, mappedInput.hasTouch() ? 0 : UITheme::getInstance().getMetrics().buttonHintsHeight);
  rows[0].subtitle = settings.key.empty() ? tr(STR_NOT_SET) : "******";
  rows[1].subtitle = settings.model.c_str();
  freeink::ui::ListProps props;
  props.items = rows;
  props.count = 2;
  props.action = ACTION_ROW;
  props.inputMask = freeink::ui::InputTouch;
  props.valueInset = 8;
  syncListViewport(screen, props);
  settingsui::drawRows(screen, props, false);
}
