#pragma once

#include "activities/UiListActivity.h"

class AiSettingsActivity final : public UiListActivity {
 public:
  AiSettingsActivity(GfxRenderer& renderer, MappedInputManager& input);

 private:
  freeink::ui::ListItem rows[2]{};

  int listCount() const override { return 2; }
  const char* headerTitle() const override;
  void activateIndex(int index) override;
  void buildScreen(UiScreen& screen) override;
};
