#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "PetArt.h"
#include "PetModel.h"
#include "activities/Activity.h"
#include "components/Rect.h"

// The pet firmware's only home: the pet in its room, its needs, and four big
// buttons (eat, play, chat, sleep). Eating and chatting open Maatje's quiz,
// story and chat screens (MaatjeActivity, Launch::Pet); what the child earns
// there comes back as food and fun. Penalties are played right here.
class PetActivity final : public Activity {
 public:
  static constexpr const char* kName = "Pet";

  explicit PetActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity(kName, renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  void prepareForSleep() override;

  // AI button held: talk to the pet.
  void beginTalk();

  // The Sleep button asks main.cpp to put the device, and the pet, to sleep.
  static bool takeSleepRequest();
  // Serial test hook (CMD:PET_TAP x y), consumed on the next loop().
  static void injectTap(int x, int y);

  // The on-screen controls (public so the icon lookup in the .cpp can name them).
  enum class Btn : uint8_t {
    Feed,
    Play,
    Chat,
    Sleep,
    Creature,
    Egg,
    Poop0,
    Poop1,
    Poop2,
    Math,
    German,
    Football,
    Facts,
    Penalty,
    Story,
    Joke,
    Riddle,
    Back,
    Left,
    Middle,
    Right,
    Next,
    Again,
  };

 private:
  enum class Screen : uint8_t { Room, Feed, Play, Penalty };
  struct Button {
    Rect rect;
    Btn id;
  };
  enum class Kick : uint8_t { Aim, Result, Done };

  // --- state (mutated under RenderLock, read by render()) ---
  pet::State pet_;
  Screen screen_ = Screen::Room;
  bool sound_ = true;
  std::string say_;          // speech bubble; empty = the mood line
  uint32_t sayUntilMs_ = 0;  // 0 = until the next action
  pet::art::Face face_ = pet::art::Face::Happy;
  uint32_t faceUntilMs_ = 0;
  uint32_t lastTickMs_ = 0;
  uint32_t lastSaveMs_ = 0;
  uint32_t lastPatMs_ = 0;
  int moodVariant_ = 0;
  int lastHour_ = -1;
  int fastRefreshes_ = 0;
  Screen lastRendered_ = Screen::Room;
  bool firstRender_ = true;
  uint32_t wifiJoinMs_ = 0;  // when the current background join started; 0 = none
  uint8_t wifiAttempt_ = 0;

  // Penalties: ten kicks, the child shoots on even ones.
  int kick_ = 0;
  Kick kickPhase_ = Kick::Aim;
  int shot_ = 1;    // 0 left, 1 middle, 2 right
  int keeper_ = 1;  // where the keeper dived
  bool scored_ = false;
  int childGoals_ = 0;
  int petGoals_ = 0;
  int childSaves_ = 0;
  uint8_t kickResults_[10] = {};  // 0 pending, 1 goal, 2 miss

  // Input
  void handleButtons();
  void tap(int x, int y);
  void press(Btn id);

  // Flows
  void show(Screen screen);
  void sayNow(const std::string& text, pet::art::Face face, uint32_t forMs = 6000);
  void tick(bool force);
  void hatch();
  void askName();
  void visit(uint8_t start);  // MaatjeActivity::Start
  void afterVisit(uint8_t start);
  void startPenalties();
  void kickBall(int side);
  void nextKick();
  void sleepNow();
  void startWifi();
  void pollWifi();
  void persist();
  std::string role() const;

  // Layout and drawing
  std::vector<Button> layout() const;
  int groundY() const;
  Rect roomRect() const;
  pet::art::Face currentFace() const;
  std::string moodLine() const;
  const char* label(Btn id) const;
  void drawStatus() const;
  void drawNeeds() const;
  void drawRoom() const;
  void drawBubble(const Rect& room) const;
  void drawPicker(const char* title, const char* hint, const std::vector<Button>& buttons) const;
  void drawPenalty() const;
  void drawButton(const Button& button) const;
  void drawIcon(Btn id, int cx, int cy, int size) const;
  int drawWrapped(int font, const Rect& rect, const std::string& text, bool centered, int maxLines,
                  EpdFontFamily::Style style = EpdFontFamily::REGULAR) const;
};

// Drawn straight onto the panel on the way into deep sleep: the pet asleep
// (or the egg waiting), so the e-ink shows it while the device is off.
class PetSleepActivity final : public Activity {
 public:
  explicit PetSleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Sleep", renderer, mappedInput) {}
  void onEnter() override;
};
