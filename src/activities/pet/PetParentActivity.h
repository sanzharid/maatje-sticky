#pragma once

#include <cstdint>
#include <vector>

#include "activities/Activity.h"
#include "components/Rect.h"

// The parents' corner of the pet firmware, behind a 5-second hold of the AI
// button and Up together: Wi-Fi, the phone page (File Transfer, where the
// /applab page takes the Gemini key and the SD card holds profiel.txt),
// firmware from the SD card, sound, and a fresh egg.
class PetParentActivity final : public Activity {
 public:
  explicit PetParentActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("PetParent", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

  static void injectTap(int x, int y);

 private:
  enum class Btn : uint8_t { Wifi, Phone, Firmware, Sound, Reset, Back };
  struct Button {
    Rect rect;
    Btn id;
  };

  bool sound_ = true;
  bool confirmReset_ = false;
  bool ownsWifi_ = false;

  void press(Btn id);
  std::vector<Button> layout() const;
};
