#include "PetParentActivity.h"

#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>

#include "PetStore.h"
#include "WifiCredentialStore.h"
#include "activities/apps/applab/AppLabStore.h"
#include "activities/apps/maatje/MaatjeStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#include "fontIds.h"

namespace {

constexpr int kMargin = 16;
constexpr int kGap = 12;  // >= 6 px between controls (AGENTS rule 14)
constexpr int kRowH = 76;
constexpr int kTitleFont = NOTOSANS_18_FONT_ID;
constexpr int kBodyFont = NOTOSANS_16_FONT_ID;
constexpr int kSmallFont = UI_12_FONT_ID;

bool tapPending = false;
int tapX = 0;
int tapY = 0;

bool contains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

}  // namespace

void PetParentActivity::injectTap(const int x, const int y) {
  tapPending = true;
  tapX = x;
  tapY = y;
}

void PetParentActivity::onEnter() {
  Activity::onEnter();
  MaatjeStore store;
  store.load();
  sound_ = store.sound;
  APPLAB_STORE.loadFromFile();
  WIFI_STORE.loadFromFile();
  LOG_INF("PET", "Parent screen open");
  requestUpdate();
}

void PetParentActivity::onExit() {
  if (ownsWifi_ && WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  Activity::onExit();
}

void PetParentActivity::loop() {
  if (tapPending) {
    tapPending = false;
    for (const Button& b : layout()) {
      if (contains(b.rect, tapX, tapY)) {
        press(b.id);
        return;
      }
    }
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    activityManager.goHome();
    return;
  }
  int x = 0;
  int y = 0;
  if (!mappedInput.wasScreenTapped(x, y)) return;
  for (const Button& b : layout()) {
    if (contains(b.rect, x, y)) {
      press(b.id);
      return;
    }
  }
}

void PetParentActivity::press(const Btn id) {
  if (id != Btn::Reset && confirmReset_) {
    RenderLock lock(*this);
    confirmReset_ = false;
  }
  switch (id) {
    case Btn::Wifi:
      ownsWifi_ = true;
      startActivityForResultWith<WifiSelectionActivity>([](const ActivityResult&) {});
      break;
    case Btn::Phone:
      activityManager.goToFileTransfer();
      break;
    case Btn::Firmware:
      activityManager.replaceActivityWith<SdFirmwareUpdateActivity>(false);
      break;
    case Btn::Sound: {
      MaatjeStore store;
      store.load();
      store.sound = !store.sound;
      store.save();
      RenderLock lock(*this);
      sound_ = store.sound;
      lock.unlock();
      requestUpdate();
      break;
    }
    case Btn::Reset:
      if (!confirmReset_) {
        RenderLock lock(*this);
        confirmReset_ = true;
        lock.unlock();
        requestUpdate();
        break;
      }
      pet::reset();
      LOG_INF("PET", "Pet reset by the parent screen");
      activityManager.goHome();
      break;
    case Btn::Back:
      activityManager.goHome();
      break;
  }
}

std::vector<PetParentActivity::Button> PetParentActivity::layout() const {
  std::vector<Button> out;
  out.reserve(6);
  const int w = renderer.getScreenWidth() - 2 * kMargin;
  int y = 92;
  for (const Btn id : {Btn::Wifi, Btn::Phone, Btn::Firmware, Btn::Sound, Btn::Reset}) {
    out.push_back(Button{Rect{kMargin, y, w, kRowH}, id});
    y += kRowH + kGap;
  }
  const int h = renderer.getScreenHeight();
  out.push_back(Button{Rect{kMargin, h - kMargin - kRowH, w, kRowH}, Btn::Back});
  return out;
}

void PetParentActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const int w = renderer.getScreenWidth();
  renderer.drawText(kTitleFont, kMargin, 24, tr(STR_PET_PARENT), true, EpdFontFamily::BOLD);

  pet::State s;
  pet::load(s);
  const char* name = s.name.empty() ? tr(STR_PET_DEFAULT_NAME) : s.name.c_str();
  char back[64];
  snprintf(back, sizeof(back), tr(STR_PET_PARENT_BACK), name);

  const auto buttons = layout();
  for (const Button& b : buttons) {
    const Rect& r = b.rect;
    const bool primary = b.id == Btn::Back;
    const bool warn = b.id == Btn::Reset && confirmReset_;
    if (primary || warn) {
      renderer.fillRoundedRect(r.x, r.y, r.width, r.height, 14, Color::Black);
    } else {
      renderer.fillRoundedRect(r.x, r.y, r.width, r.height, 14, Color::White);
      renderer.drawRoundedRect(r.x, r.y, r.width, r.height, 2, 14, true);
    }
    const char* text = "";
    switch (b.id) {
      case Btn::Wifi:
        text = tr(STR_PET_PARENT_WIFI);
        break;
      case Btn::Phone:
        text = tr(STR_PET_PARENT_PHONE);
        break;
      case Btn::Firmware:
        text = tr(STR_PET_PARENT_FIRMWARE);
        break;
      case Btn::Sound:
        text = sound_ ? tr(STR_PET_PARENT_SOUND_ON) : tr(STR_PET_PARENT_SOUND_OFF);
        break;
      case Btn::Reset:
        text = confirmReset_ ? tr(STR_PET_PARENT_RESET_CONFIRM) : tr(STR_PET_PARENT_RESET);
        break;
      case Btn::Back:
        text = back;
        break;
    }
    const auto lines = renderer.wrappedText(kBodyFont, text, r.width - 32, 2, EpdFontFamily::BOLD);
    const int lh = renderer.getLineHeight(kBodyFont);
    int ty = r.y + (r.height - static_cast<int>(lines.size()) * lh) / 2;
    for (const std::string& line : lines) {
      renderer.drawText(kBodyFont, r.x + 20, ty, line.c_str(), !(primary || warn), EpdFontFamily::BOLD);
      ty += lh;
    }
  }

  // Status lines between the list and Back.
  const int lh = renderer.getLineHeight(kSmallFont);
  int y = buttons[4].rect.y + kRowH + 18;
  char line[128];
  renderer.drawText(kSmallFont, kMargin, y,
                    APPLAB_STORE.hasKey() ? tr(STR_PET_PARENT_KEY_OK) : tr(STR_PET_PARENT_KEY_MISSING));
  y += lh + 4;
  const std::string ssid = WIFI_STORE.getLastConnectedSsid();
  snprintf(line, sizeof(line), tr(STR_PET_PARENT_WIFI_SAVED), ssid.empty() ? "-" : ssid.c_str());
  renderer.drawText(kSmallFont, kMargin, y, line);
  y += lh + 4;
  snprintf(line, sizeof(line), tr(STR_PET_PARENT_STATS), name, static_cast<unsigned>(s.xp),
           pet::ageDays(s, pet::now()) + 1, static_cast<unsigned>(s.goals));
  renderer.drawText(kSmallFont, kMargin, y, line);
  y += lh + 4;
  snprintf(line, sizeof(line), tr(STR_PET_PARENT_BATTERY), static_cast<unsigned>(powerManager.getBatteryPercentage()),
           CROSSPOINT_VERSION);
  renderer.drawText(kSmallFont, kMargin, y, line);
  (void)w;
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}
