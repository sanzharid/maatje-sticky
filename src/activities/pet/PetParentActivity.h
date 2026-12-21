#pragma once

#include <cstdint>
#include <vector>

#include "activities/Activity.h"
#include "components/Rect.h"

// The parents' corner of the pet firmware, behind a 5-second hold of the AI
// button and Up together: Wi-Fi, the phone page (File Transfer, where the
// /applab page takes the Gemini key and the SD card holds profiel.txt),
// online updates from GitHub Releases (PetOta), firmware from the SD card,
// sound, and a fresh egg.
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
  enum class Btn : uint8_t { Wifi, Phone, Update, Firmware, Sound, Reset, Back };
  struct Button {
    Rect rect;
    Btn id;
  };

  bool sound_ = true;
  bool confirmReset_ = false;
  bool ownsWifi_ = false;
  // Online update: joining Wi-Fi first, then the check runs on a worker task.
  bool otaWaitingWifi_ = false;
  bool otaWifiFailed_ = false;
  unsigned long otaWifiDeadline_ = 0;
  unsigned long otaWifiTryMs_ = 0;  // when the current saved network was tried
  size_t otaWifiAttempt_ = 0;
  unsigned long otaLastRedraw_ = 0;
  int otaShownPercent_ = -1;
  uint8_t otaShownState_ = 0;

  void pressUpdate();
  void pollUpdate();
  const char* updateLabel(char* buffer, size_t size) const;

  void press(Btn id);
  std::vector<Button> layout() const;
};
