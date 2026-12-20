#include "PetActivity.h"

#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>
#include <esp_random.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "HalStorage.h"
#include "NetworkStartup.h"
#include "PetStore.h"
#include "WifiCredentialStore.h"
#include "activities/apps/applab/AppLabStore.h"
#include "activities/apps/maatje/MaatjeActivity.h"
#include "activities/apps/maatje/MaatjeSound.h"
#include "activities/apps/maatje/MaatjeStore.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "fontIds.h"

using pet::Stage;
using pet::art::Face;

namespace {

constexpr int kMargin = 16;
constexpr int kGap = 12;  // >= 6 px between controls (AGENTS rule 14)
constexpr int kButtonH = 100;
constexpr int kStatusH = 58;
constexpr int kTitleFont = NOTOSANS_18_FONT_ID;
constexpr int kBodyFont = NOTOSANS_16_FONT_ID;
constexpr int kSmallFont = UI_12_FONT_ID;
constexpr uint32_t kTickMs = 60000;
constexpr uint32_t kSaveMs = 5 * 60000;
constexpr uint32_t kPatCooldownMs = 3000;
constexpr size_t kMaxNameBytes = 14;
constexpr int kKicks = 10;

bool sleepRequested = false;
bool tapPending = false;
int tapX = 0;
int tapY = 0;

bool contains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

using pet::sprites::Icon;

// The illustrated icon for a button, or kIconCount for none.
Icon iconFor(const PetActivity::Btn id) {
  using Btn = PetActivity::Btn;
  switch (id) {
    case Btn::Feed:
      return Icon::Bowl;
    case Btn::Play:
      return Icon::Ball;
    case Btn::Chat:
      return Icon::Chat;
    case Btn::Sleep:
      return Icon::Moon;
    case Btn::Math:
      return Icon::Math;
    case Btn::German:
      return Icon::German;
    case Btn::Football:
      return Icon::Football;
    case Btn::Facts:
      return Icon::Facts;
    case Btn::Penalty:
      return Icon::Penalty;
    case Btn::Story:
      return Icon::Story;
    case Btn::Joke:
      return Icon::Joke;
    case Btn::Riddle:
      return Icon::Riddle;
    default:
      return Icon::kIconCount;
  }
}

// Where the poops lie on the room's floor: centre x (negative counts from the
// right edge) and bottom y relative to the ground line.
constexpr int kPoopDx[] = {52, 118, -62};
constexpr int kPoopDy[] = {44, 30, -38};

int poopX(const int i, const int w) { return kPoopDx[i] >= 0 ? kPoopDx[i] : w + kPoopDx[i]; }

StrId stageName(const Stage stage) {
  switch (stage) {
    case Stage::Kid:
      return StrId::STR_PET_STAGE_KID;
    case Stage::Teen:
      return StrId::STR_PET_STAGE_TEEN;
    case Stage::Champ:
      return StrId::STR_PET_STAGE_CHAMP;
    case Stage::Egg:
      return StrId::STR_PET_EGG;
    case Stage::Baby:
    case Stage::Count:
      break;
  }
  return StrId::STR_PET_STAGE_BABY;
}

int eggCracks(const pet::State& s) { return std::min(3, s.eggTaps * 4 / pet::kEggTapsToHatch); }

std::string format(const char* pattern, const char* value) {
  char buffer[160];
  snprintf(buffer, sizeof(buffer), pattern, value);
  return buffer;
}

std::string format(const char* pattern, const int value) {
  char buffer[160];
  snprintf(buffer, sizeof(buffer), pattern, value);
  return buffer;
}

const char* displayName(const pet::State& s) { return s.name.empty() ? tr(STR_PET_DEFAULT_NAME) : s.name.c_str(); }

void drawGloves(const GfxRenderer& r, const int cx, const int cy) {
  for (int side = -1; side <= 1; side += 2) {
    const int x = cx + side * 26;
    pet::art::ring(r, x, cy, 20, 24, 4);
    pet::art::fillEllipse(r, x - side * 18, cy + 4, 8, 10, Color::Black);  // thumb
    r.fillRect(x - 16, cy + 16, 32, 8, true);                            // cuff
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle

bool PetActivity::takeSleepRequest() {
  const bool requested = sleepRequested;
  sleepRequested = false;
  return requested;
}

void PetActivity::injectTap(const int x, const int y) {
  tapPending = true;
  tapX = x;
  tapY = y;
}

// Joins the saved network in the background as soon as the pet is on screen,
// so Maatje's quizzes, jokes and chat don't each wait for a fresh join. Wi-Fi
// then stays on (with automatic reconnects) until the device sleeps. Only for
// a hatched pet with a Gemini key: the egg needs no network.
void PetActivity::startWifi() {
  if (pet_.stage == Stage::Egg || WiFi.getMode() != WIFI_MODE_NULL) return;
  APPLAB_STORE.loadFromFile();
  if (!APPLAB_STORE.hasKey()) return;
  if (WIFI_STORE.getCredentialCount() == 0) WIFI_STORE.loadFromFile();
  if (WIFI_STORE.getCredentialCount() == 0) return;
  WiFi.persistent(false);
  if (!NetworkStartup::setMode(renderer, WIFI_STA)) return;
  wifiAttempt_ = 0;
  if (NetworkStartup::beginSavedNetwork(wifiAttempt_)) wifiJoinMs_ = millis();
}

// While the background join hasn't worked, move on to the next saved network
// every 15 s (the radio's own reconnects keep retrying the current one).
void PetActivity::pollWifi() {
  if (wifiJoinMs_ == 0) return;
  if (WiFi.status() == WL_CONNECTED) {
    wifiJoinMs_ = 0;
    return;
  }
  if (!(WiFi.getMode() & WIFI_MODE_STA)) {
    wifiJoinMs_ = 0;  // someone turned Wi-Fi off
    return;
  }
  if (millis() - wifiJoinMs_ < 15000 || WIFI_STORE.getCredentialCount() < 2) return;
  if (NetworkStartup::beginSavedNetwork(++wifiAttempt_)) wifiJoinMs_ = millis();
}

void PetActivity::onEnter() {
  Activity::onEnter();
  MaatjeStore store;
  store.load();  // creates the folder and the profile on a first start
  sound_ = store.sound;

  const bool existed = pet::load(pet_);
  const int64_t now = pet::now();
  const int64_t gap = (pet_.updatedAt > 0 && now > pet_.updatedAt) ? now - pet_.updatedAt : 0;
  // The device was asleep since the last update, and so was the pet.
  const pet::Event event = pet::advance(pet_, now, true, esp_random());
  moodVariant_ = static_cast<int>(esp_random() % 3);
  lastHour_ = pet::localHour();

  if (pet_.stage == Stage::Egg) {
    say_ = pet_.eggTaps > 0 ? tr(STR_PET_EGG_CRACK) : tr(STR_PET_EGG_HELLO);
  } else if (event.grew) {
    sayNow(format(tr(STR_PET_GREW), I18N.get(stageName(pet_.stage))), Face::Excited, 15000);
  } else if (gap >= 6 * 3600 && lastHour_ >= 5 && lastHour_ < 12) {
    sayNow(tr(STR_PET_MORNING), Face::Happy, 15000);
  } else if (gap >= 20 * 60) {
    sayNow(tr(STR_PET_WELCOME), Face::Excited, 10000);
  } else if (event.pooped) {
    sayNow(tr(STR_PET_POOPED), Face::Sad, 10000);
  }
  lastTickMs_ = millis();
  lastSaveMs_ = lastTickMs_;
  if (!existed || event.grew || event.pooped || gap > 0) persist();
  startWifi();
  LOG_INF("PET", "Pet stage %d food %d fun %d energy %d xp %u poops %d", static_cast<int>(pet_.stage),
          pet::points(pet_.food), pet::points(pet_.fun), pet::points(pet_.energy), static_cast<unsigned>(pet_.xp),
          pet_.poops);
  requestUpdate();
}

void PetActivity::onExit() {
  // Every change is saved when it happens; this only keeps the last minutes
  // of drift. A pet file removed meanwhile (a reset) stays removed.
  if (Storage.exists(pet::kPetPath)) persist();
  Activity::onExit();
}

void PetActivity::prepareForSleep() {
  if (Storage.exists(pet::kPetPath)) persist();
}

void PetActivity::persist() {
  pet::save(pet_);
  lastSaveMs_ = millis();
}

void PetActivity::loop() {
  pollWifi();
  if (tapPending) {
    tapPending = false;
    if (tapX < 0) {
      // Test hook: PET_TAP -1 -1 lists the buttons on this screen (id, centre).
      for (const Button& b : layout()) {
        LOG_INF("PET", "BTN screen=%d id=%d x=%d y=%d", static_cast<int>(screen_), static_cast<int>(b.id),
                b.rect.x + b.rect.width / 2, b.rect.y + b.rect.height / 2);
      }
      LOG_INF("PET", "BTN end");
    } else {
      LOG_INF("PET", "Injected tap %d,%d", tapX, tapY);
      tap(tapX, tapY);
    }
  }
  handleButtons();
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) tap(x, y);
  tick(false);
}

void PetActivity::tick(const bool force) {
  const uint32_t nowMs = millis();
  bool repaint = false;
  {
    RenderLock lock(*this);
    if (sayUntilMs_ != 0 && static_cast<int32_t>(nowMs - sayUntilMs_) >= 0) {
      say_.clear();
      sayUntilMs_ = 0;
      repaint = true;
    }
    if (faceUntilMs_ != 0 && static_cast<int32_t>(nowMs - faceUntilMs_) >= 0) {
      faceUntilMs_ = 0;
      repaint = true;
    }
  }
  if (force || nowMs - lastTickMs_ >= kTickMs) {
    lastTickMs_ = nowMs;
    const int food = pet::points(pet_.food);
    const int fun = pet::points(pet_.fun);
    const int energy = pet::points(pet_.energy);
    const int poops = pet_.poops;
    pet::Event event;
    {
      RenderLock lock(*this);
      event = pet::advance(pet_, pet::now(), false, esp_random());
    }
    const int hour = pet::localHour();
    if (food != pet::points(pet_.food) || fun != pet::points(pet_.fun) || energy != pet::points(pet_.energy) ||
        poops != pet_.poops || hour != lastHour_) {
      repaint = true;
    }
    lastHour_ = hour;
    if (event.grew) {
      sayNow(format(tr(STR_PET_GREW), I18N.get(stageName(pet_.stage))), Face::Excited, 15000);
      if (sound_) maatje::playTune(maatje::Tune::Fanfare);
      persist();
    } else if (event.pooped) {
      sayNow(tr(STR_PET_POOPED), Face::Sad, 10000);
      persist();
    }
  }
  if (nowMs - lastSaveMs_ >= kSaveMs) persist();
  if (repaint && screen_ == Screen::Room) requestUpdate();
}

// ---------------------------------------------------------------------------
// Input

void PetActivity::handleButtons() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    if (screen_ != Screen::Room) show(Screen::Room);
    return;
  }
  // A click of the AI button pats the pet (or taps the egg).
  if (screen_ == Screen::Room && mappedInput.wasReleased(Button::Confirm)) {
    press(pet_.stage == Stage::Egg ? Btn::Egg : Btn::Creature);
  }
}

void PetActivity::tap(const int x, const int y) {
  for (const Button& button : layout()) {
    if (contains(button.rect, x, y)) {
      press(button.id);
      return;
    }
  }
}

void PetActivity::press(const Btn id) {
  const bool navigation = id != Btn::Creature && id != Btn::Egg && id < Btn::Poop0;
  if (sound_ && (navigation || id > Btn::Poop2)) maatje::playTune(maatje::Tune::Tap);
  switch (id) {
    case Btn::Feed:
      show(Screen::Feed);
      break;
    case Btn::Play:
      show(Screen::Play);
      break;
    case Btn::Chat:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Chat));
      break;
    case Btn::Sleep:
      sleepNow();
      break;
    case Btn::Creature: {
      const uint32_t now = millis();
      if (now - lastPatMs_ < kPatCooldownMs) break;
      lastPatMs_ = now;
      {
        RenderLock lock(*this);
        pet::pat(pet_);
      }
      sayNow(tr(STR_PET_PAT), Face::Love, 4000);
      if (sound_) maatje::playTune(maatje::Tune::Tap);
      break;
    }
    case Btn::Egg: {
      bool hatched = false;
      {
        RenderLock lock(*this);
        hatched = pet::tapEgg(pet_, pet::now());
        say_ = tr(STR_PET_EGG_CRACK);
        sayUntilMs_ = 0;
      }
      if (hatched) {
        hatch();
      } else {
        if (sound_) maatje::playTune(maatje::Tune::Tap);
        persist();
        requestUpdate();
      }
      break;
    }
    case Btn::Poop0:
    case Btn::Poop1:
    case Btn::Poop2: {
      {
        RenderLock lock(*this);
        if (!pet::clean(pet_)) break;
      }
      sayNow(tr(STR_PET_CLEANED), Face::Excited, 5000);
      if (sound_) maatje::playTune(maatje::Tune::Correct);
      persist();
      break;
    }
    case Btn::Math:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Math));
      break;
    case Btn::German:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::German));
      break;
    case Btn::Football:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Football));
      break;
    case Btn::Facts:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Facts));
      break;
    case Btn::Story:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Story));
      break;
    case Btn::Joke:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Joke));
      break;
    case Btn::Riddle:
      visit(static_cast<uint8_t>(MaatjeActivity::Start::Riddle));
      break;
    case Btn::Penalty:
      startPenalties();
      break;
    case Btn::Back:
      if (screen_ == Screen::Penalty && kickPhase_ == Kick::Done) {
        const char* name = displayName(pet_);
        if (childGoals_ > petGoals_) {
          sayNow(tr(STR_PET_WON), Face::Love, 8000);
        } else if (childGoals_ < petGoals_) {
          sayNow(format(tr(STR_PET_LOST), name), Face::Excited, 8000);
        } else {
          sayNow(tr(STR_PET_DRAW), Face::Happy, 8000);
        }
      }
      show(Screen::Room);
      break;
    case Btn::Left:
      kickBall(0);
      break;
    case Btn::Middle:
      kickBall(1);
      break;
    case Btn::Right:
      kickBall(2);
      break;
    case Btn::Next:
      nextKick();
      break;
    case Btn::Again:
      startPenalties();
      break;
  }
}

// ---------------------------------------------------------------------------
// Flows

void PetActivity::show(const Screen screen) {
  {
    RenderLock lock(*this);
    screen_ = screen;
  }
  requestUpdate();
}

void PetActivity::sayNow(const std::string& text, const Face face, const uint32_t forMs) {
  {
    RenderLock lock(*this);
    say_ = text;
    const uint32_t now = millis();
    sayUntilMs_ = forMs == 0 ? 0 : now + forMs;
    face_ = face;
    faceUntilMs_ = now + std::max<uint32_t>(forMs, 3000);
    if (faceUntilMs_ == 0) faceUntilMs_ = 1;
  }
  requestUpdate();
}

void PetActivity::hatch() {
  persist();
  if (sound_) maatje::playTune(maatje::Tune::Fanfare);
  sayNow(tr(STR_PET_HATCHED), Face::Excited, 0);
  requestUpdateAndWait();
  delay(1500);  // let the new pet be seen before the keyboard covers it
  askName();
}

void PetActivity::askName() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        std::string name;
        if (!result.isCancelled) {
          name = std::get<KeyboardResult>(result.data).text;
          const size_t first = name.find_first_not_of(" \t\r\n");
          const size_t last = name.find_last_not_of(" \t\r\n");
          name = first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
          if (name.size() > kMaxNameBytes) name.resize(kMaxNameBytes);
        }
        {
          RenderLock lock(*this);
          pet_.name = name.empty() ? std::string(tr(STR_PET_DEFAULT_NAME)) : name;
        }
        persist();
        sayNow(format(tr(STR_PET_NAMED), pet_.name.c_str()), Face::Excited, 12000);
      },
      tr(STR_PET_NAME_PROMPT), std::string(), kMaxNameBytes);
}

std::string PetActivity::role() const {
  static constexpr const char* kStages[] = {"ei", "baby", "pupil", "junior", "kampioen"};
  const char* stage = kStages[std::min(static_cast<int>(pet_.stage), 4)];
  const char* feeling = "blij";
  switch (pet::mood(pet_, pet::localHour())) {
    case pet::Mood::Happy:
      feeling = "blij en vrolijk";
      break;
    case pet::Mood::Okay:
      feeling = "best goed";
      break;
    case pet::Mood::Hungry:
      feeling = "je hebt honger";
      break;
    case pet::Mood::Sleepy:
      feeling = "je bent een beetje moe";
      break;
    case pet::Mood::Bored:
      feeling = "je verveelt je een beetje";
      break;
    case pet::Mood::Dirty:
      feeling = "er ligt poep naast je, bah";
      break;
  }
  std::string r = "Jij bent ";
  r += displayName(pet_);
  r += ", het huisdiertje van het kind: een vrolijk wezentje dat uit een ei kwam en in dit apparaat woont. Je bent nu een ";
  r += stage;
  r += ". Hoe je je nu voelt: ";
  r += feeling;
  r += ". Je eet sommen en quizvragen: elk goed antwoord is een hapje. Je houdt van voetbal en penalty's nemen. "
       "Praat als dit huisdiertje, in de ik-vorm, vrolijk en lief. Als hij vraagt wat je bent: je bent een "
       "computer-huisdiertje en een slim computerprogramma helpt je praten.";
  return r;
}

void PetActivity::visit(const uint8_t start) {
  if (pet_.stage == Stage::Egg) return;
  {
    RenderLock lock(*this);
    screen_ = Screen::Room;  // where the visit returns to
  }
  persist();
  MaatjeActivity::setPetRole(role());
  MaatjeActivity::setPetLook(static_cast<int>(pet_.stage), displayName(pet_));
  MaatjeActivity::takePetStats();  // count this visit only
  startActivityForResultWith<MaatjeActivity>([this, start](const ActivityResult&) { afterVisit(start); },
                                             MaatjeActivity::Launch::Pet, static_cast<MaatjeActivity::Start>(start));
}

void PetActivity::beginTalk() {
  if (pet_.stage == Stage::Egg) {
    press(Btn::Egg);
    return;
  }
  visit(static_cast<uint8_t>(MaatjeActivity::Start::Talk));
}

void PetActivity::afterVisit(const uint8_t start) {
  const MaatjeActivity::PetStats stats = MaatjeActivity::takePetStats();
  const bool quiz = start >= static_cast<uint8_t>(MaatjeActivity::Start::German) &&
                    start <= static_cast<uint8_t>(MaatjeActivity::Start::Facts);
  bool grew = false;
  {
    RenderLock lock(*this);
    pet::advance(pet_, pet::now(), false, esp_random());
    pet::feed(pet_, stats.stars);
    pet::cheer(pet_, stats.chats * 5, stats.chats);
    pet::cheer(pet_, stats.stories * 25, stats.stories * 3);
    pet::cheer(pet_, stats.rounds * 5, 0);
    grew = pet::grow(pet_, pet::now());
  }
  persist();
  LOG_INF("PET", "Visit: %d stars, %d chats, %d rounds, %d stories", stats.stars, stats.chats, stats.rounds,
          stats.stories);
  if (grew) {
    sayNow(format(tr(STR_PET_GREW), I18N.get(stageName(pet_.stage))), Face::Excited, 15000);
    if (sound_) maatje::playTune(maatje::Tune::Fanfare);
  } else if (stats.stars > 0) {
    if (pet_.food >= 95 * pet::kUnit) {
      sayNow(tr(STR_PET_FULL), Face::Love, 10000);
    } else {
      sayNow(format(tr(STR_PET_ATE), stats.stars), Face::Eating, 10000);
    }
  } else if (stats.stories > 0) {
    sayNow(tr(STR_PET_STORY_DONE), Face::Excited, 10000);
  } else if (stats.chats > 0) {
    sayNow(tr(STR_PET_CHATTED), Face::Happy, 10000);
  } else if (quiz && stats.rounds > 0) {
    sayNow(tr(STR_PET_ATE_NONE), Face::Okay, 10000);
  } else {
    requestUpdate();
  }
}

void PetActivity::sleepNow() {
  persist();
  sleepRequested = true;
}

void PetActivity::startPenalties() {
  {
    RenderLock lock(*this);
    screen_ = Screen::Penalty;
    kick_ = 0;
    kickPhase_ = Kick::Aim;
    childGoals_ = 0;
    petGoals_ = 0;
    childSaves_ = 0;
    std::fill(std::begin(kickResults_), std::end(kickResults_), 0);
  }
  requestUpdate();
}

void PetActivity::kickBall(const int side) {
  if (kickPhase_ != Kick::Aim) return;
  const bool childShoots = kick_ % 2 == 0;
  const int other = static_cast<int>(esp_random() % 3);
  {
    RenderLock lock(*this);
    shot_ = childShoots ? side : other;
    keeper_ = childShoots ? other : side;
    scored_ = shot_ != keeper_;
    if (scored_) {
      if (childShoots) {
        ++childGoals_;
      } else {
        ++petGoals_;
      }
    } else if (!childShoots) {
      ++childSaves_;
    }
    kickResults_[kick_] = scored_ ? 1 : 2;
    kickPhase_ = Kick::Result;
  }
  if (sound_) {
    const bool goodForChild = childShoots == scored_;
    maatje::playTune(goodForChild ? maatje::Tune::Correct : maatje::Tune::Wrong);
  }
  requestUpdate();
}

void PetActivity::nextKick() {
  if (kickPhase_ != Kick::Result) return;
  if (kick_ + 1 < kKicks) {
    RenderLock lock(*this);
    ++kick_;
    kickPhase_ = Kick::Aim;
    lock.unlock();
    requestUpdate();
    return;
  }
  {
    RenderLock lock(*this);
    kickPhase_ = Kick::Done;
    pet::cheer(pet_, 15, childGoals_ + childSaves_);
    pet_.goals += static_cast<uint32_t>(childGoals_);
    pet_.saves += static_cast<uint32_t>(childSaves_);
    pet::grow(pet_, pet::now());
  }
  persist();
  if (sound_ && childGoals_ >= petGoals_) maatje::playTune(maatje::Tune::Fanfare);
  requestUpdate();
}

// ---------------------------------------------------------------------------
// Layout

Rect PetActivity::roomRect() const {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int top = kStatusH + 62;
  const int bottom = h - kMargin - 2 * kButtonH - 2 * kGap;
  return Rect{0, top, w, bottom - top};
}

int PetActivity::groundY() const {
  const Rect room = roomRect();
  return room.y + room.height - 52;  // the middle of the rug in the room picture
}

std::vector<PetActivity::Button> PetActivity::layout() const {
  std::vector<Button> out;
  out.reserve(8);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int innerW = w - 2 * kMargin;
  const int half = (innerW - kGap) / 2;

  switch (screen_) {
    case Screen::Room: {
      const int ground = groundY();
      if (pet_.stage == Stage::Egg) {
        const auto& egg = pet::art::egg(0);
        out.push_back(Button{Rect{w / 2 - egg.width / 2 - 10, ground + 14 - egg.height, egg.width + 20, egg.height},
                             Btn::Egg});
        break;
      }
      // Poops first: the third one can sit against a big pet, and tap()
      // takes the first match.
      const auto& poop = pet::art::icon(Icon::Poop);
      for (int i = 0; i < pet_.poops && i < pet::kMaxPoops; ++i) {
        const int bottom = ground + kPoopDy[i];
        out.push_back(Button{Rect{poopX(i, w) - poop.width / 2 - 4, bottom - poop.height - 4, poop.width + 8,
                                  poop.height + 8},
                             static_cast<Btn>(static_cast<int>(Btn::Poop0) + i)});
      }
      const auto& body = pet::art::pet(pet_.stage, Face::Happy);
      out.push_back(Button{Rect{w / 2 - body.width / 2 - 8, ground - body.height - 8, body.width + 16, body.height + 14},
                           Btn::Creature});
      const int y0 = h - kMargin - 2 * kButtonH - kGap;
      out.push_back(Button{Rect{kMargin, y0, half, kButtonH}, Btn::Feed});
      out.push_back(Button{Rect{kMargin + half + kGap, y0, half, kButtonH}, Btn::Play});
      out.push_back(Button{Rect{kMargin, y0 + kButtonH + kGap, half, kButtonH}, Btn::Chat});
      out.push_back(Button{Rect{kMargin + half + kGap, y0 + kButtonH + kGap, half, kButtonH}, Btn::Sleep});
      break;
    }
    case Screen::Feed:
    case Screen::Play: {
      const int top = 176;
      const int backH = 84;
      const int backY = h - kMargin - backH;
      const int tileH = (backY - kGap - top - kGap) / 2;
      const bool feed = screen_ == Screen::Feed;
      const Btn ids[] = {feed ? Btn::Math : Btn::Penalty, feed ? Btn::German : Btn::Story,
                         feed ? Btn::Football : Btn::Joke, feed ? Btn::Facts : Btn::Riddle};
      for (int i = 0; i < 4; ++i) {
        const int x = kMargin + (i % 2) * (half + kGap);
        const int y = top + (i / 2) * (tileH + kGap);
        out.push_back(Button{Rect{x, y, half, tileH}, ids[i]});
      }
      out.push_back(Button{Rect{kMargin, backY, innerW, backH}, Btn::Back});
      break;
    }
    case Screen::Penalty: {
      const int backH = 78;
      const int backY = h - kMargin - backH;
      const int rowH = 104;
      const int rowY = backY - kGap - rowH;
      if (kickPhase_ == Kick::Aim) {
        const int third = (innerW - 2 * kGap) / 3;
        out.push_back(Button{Rect{kMargin, rowY, third, rowH}, Btn::Left});
        out.push_back(Button{Rect{kMargin + third + kGap, rowY, third, rowH}, Btn::Middle});
        out.push_back(Button{Rect{kMargin + 2 * (third + kGap), rowY, third, rowH}, Btn::Right});
        out.push_back(Button{Rect{kMargin, backY, innerW, backH}, Btn::Back});
      } else if (kickPhase_ == Kick::Result) {
        out.push_back(Button{Rect{kMargin, rowY, innerW, rowH}, Btn::Next});
        out.push_back(Button{Rect{kMargin, backY, innerW, backH}, Btn::Back});
      } else {
        out.push_back(Button{Rect{kMargin, rowY, innerW, rowH}, Btn::Again});
        out.push_back(Button{Rect{kMargin, backY, innerW, backH}, Btn::Back});
      }
      break;
    }
  }
  return out;
}

const char* PetActivity::label(const Btn id) const {
  switch (id) {
    case Btn::Feed:
      return tr(STR_PET_FEED);
    case Btn::Play:
      return tr(STR_PET_PLAY);
    case Btn::Chat:
      return tr(STR_PET_CHAT);
    case Btn::Sleep:
      return tr(STR_PET_SLEEP);
    case Btn::Math:
      return tr(STR_MAATJE_MATH);
    case Btn::German:
      return tr(STR_MAATJE_GERMAN);
    case Btn::Football:
      return tr(STR_MAATJE_FOOTBALL);
    case Btn::Facts:
      return tr(STR_MAATJE_FACTS);
    case Btn::Penalty:
      return tr(STR_PET_PENALTY);
    case Btn::Story:
      return tr(STR_MAATJE_STORY);
    case Btn::Joke:
      return tr(STR_MAATJE_JOKE);
    case Btn::Riddle:
      return tr(STR_MAATJE_RIDDLE);
    case Btn::Back:
      return (screen_ == Screen::Penalty && kickPhase_ == Kick::Done) ? tr(STR_PET_DONE) : tr(STR_PET_BACK);
    case Btn::Left:
      return tr(STR_PET_LEFT);
    case Btn::Middle:
      return tr(STR_PET_MIDDLE);
    case Btn::Right:
      return tr(STR_PET_RIGHT);
    case Btn::Next:
      return tr(STR_PET_NEXT);
    case Btn::Again:
      return tr(STR_PET_AGAIN);
    case Btn::Creature:
    case Btn::Egg:
    case Btn::Poop0:
    case Btn::Poop1:
    case Btn::Poop2:
      break;
  }
  return "";
}

Face PetActivity::currentFace() const {
  if (faceUntilMs_ != 0) return face_;
  switch (pet::mood(pet_, lastHour_ < 0 ? 12 : lastHour_)) {
    case pet::Mood::Happy:
      return Face::Happy;
    case pet::Mood::Okay:
      return Face::Okay;
    case pet::Mood::Sleepy:
      return Face::Sleepy;
    case pet::Mood::Hungry:
    case pet::Mood::Bored:
    case pet::Mood::Dirty:
      return Face::Sad;
  }
  return Face::Happy;
}

std::string PetActivity::moodLine() const {
  if (pet_.stage == Stage::Egg) return tr(STR_PET_TAP_EGG);
  const int hour = lastHour_ < 0 ? 12 : lastHour_;
  switch (pet::mood(pet_, hour)) {
    case pet::Mood::Happy: {
      static constexpr StrId kHappy[] = {StrId::STR_PET_HAPPY_1, StrId::STR_PET_HAPPY_2, StrId::STR_PET_HAPPY_3};
      return I18N.get(kHappy[moodVariant_ % 3]);
    }
    case pet::Mood::Okay:
      return tr(STR_PET_OKAY);
    case pet::Mood::Hungry:
      return tr(STR_PET_HUNGRY);
    case pet::Mood::Sleepy:
      return (hour >= 20 || hour < 6) ? tr(STR_PET_LATE) : tr(STR_PET_SLEEPY);
    case pet::Mood::Bored:
      return tr(STR_PET_BORED);
    case pet::Mood::Dirty:
      return tr(STR_PET_DIRTY);
  }
  return tr(STR_PET_OKAY);
}

// ---------------------------------------------------------------------------
// Drawing

int PetActivity::drawWrapped(const int font, const Rect& rect, const std::string& text, const bool centered,
                             const int maxLines, const EpdFontFamily::Style style) const {
  const auto lines = renderer.wrappedText(font, text.c_str(), rect.width, maxLines, style);
  const int lh = renderer.getLineHeight(font);
  int y = rect.y;
  for (const std::string& line : lines) {
    if (y > rect.y && y + lh > rect.y + rect.height) break;  // the first line always shows
    int x = rect.x;
    if (centered) x += (rect.width - renderer.getTextWidth(font, line.c_str(), style)) / 2;
    renderer.drawText(font, x, y, line.c_str(), true, style);
    y += lh;
  }
  return y - rect.y;
}

void PetActivity::drawStatus() const {
  const int w = renderer.getScreenWidth();
  const char* name = pet_.stage == Stage::Egg ? tr(STR_PET_EGG) : displayName(pet_);
  renderer.drawText(kTitleFont, kMargin, 12, name, true, EpdFontFamily::BOLD);
  if (pet_.stage != Stage::Egg) {
    const int nameW = renderer.getTextWidth(kTitleFont, name, EpdFontFamily::BOLD);
    char sub[48];
    const int days = pet::ageDays(pet_, pet::now());
    snprintf(sub, sizeof(sub), tr(STR_PET_STAGE_DAY), I18N.get(stageName(pet_.stage)), days + 1);
    renderer.drawText(kSmallFont, kMargin + nameW + 12, 20, sub);
  }
  char right[32];
  const time_t t = time(nullptr);
  const unsigned battery = powerManager.getBatteryPercentage();
  if (t >= pet::kValidEpoch) {
    struct tm local;
    localtime_r(&t, &local);
    snprintf(right, sizeof(right), "%02d:%02d   %u%%", local.tm_hour, local.tm_min, battery);
  } else {
    snprintf(right, sizeof(right), "%u%%", battery);
  }
  const int rw = renderer.getTextWidth(kSmallFont, right);
  renderer.drawText(kSmallFont, w - kMargin - rw, 20, right);
  renderer.fillRectDither(kMargin, kStatusH - 2, w - 2 * kMargin, 3, Color::DarkGray);
}

void PetActivity::drawNeeds() const {
  const int w = renderer.getScreenWidth();
  const int colW = (w - 2 * kMargin - 2 * kGap) / 3;
  const int cy = kStatusH + 30;
  const int values[] = {pet::points(pet_.food), pet::points(pet_.fun), pet::points(pet_.energy)};
  for (int i = 0; i < 3; ++i) {
    const int x = kMargin + i * (colW + kGap);
    const Icon icons[] = {Icon::BowlS, Icon::BallS, Icon::MoonS};
    pet::art::drawCentered(renderer, pet::art::icon(icons[i]), x + 20, cy);
    const int bx = x + 44;
    const int bw = colW - 44;
    const int bh = 22;
    const int by = cy - bh / 2;
    renderer.drawRoundedRect(bx, by, bw, bh, 2, 8, true);
    const int fill = (bw - 8) * values[i] / 100;
    if (fill > 0) {
      if (values[i] < 25) {
        renderer.fillRectDither(bx + 4, by + 4, fill, bh - 8, Color::DarkGray);
      } else {
        renderer.fillRect(bx + 4, by + 4, fill, bh - 8, true);
      }
    }
  }
}

void PetActivity::drawBubble(const Rect& room) const {
  const std::string text = say_.empty() ? moodLine() : say_;
  if (text.empty()) return;
  const int w = renderer.getScreenWidth();
  const int bx = 24;
  const int bw = w - 48;
  const int lh = renderer.getLineHeight(kBodyFont);
  const auto lines = renderer.wrappedText(kBodyFont, text.c_str(), bw - 32, 3);
  const int bh = static_cast<int>(lines.size()) * lh + 24;
  const int by = room.y + 4;
  // Tail towards the pet.
  const int tx = w / 2;
  const int xs[] = {tx - 16, tx + 16, tx + 4};
  const int ys[] = {by + bh - 4, by + bh - 4, by + bh + 18};
  renderer.fillPolygon(xs, ys, 3, true);
  renderer.fillRoundedRect(bx, by, bw, bh, 18, Color::White);
  renderer.drawRoundedRect(bx, by, bw, bh, 3, 18, true);
  int y = by + 12;
  for (const std::string& line : lines) {
    const int lw = renderer.getTextWidth(kBodyFont, line.c_str());
    renderer.drawText(kBodyFont, bx + (bw - lw) / 2, y, line.c_str());
    y += lh;
  }
}

void PetActivity::drawRoom() const {
  const Rect room = roomRect();
  const int w = renderer.getScreenWidth();
  const int ground = groundY();
  const auto& scene = pet::sprites::kRoom;
  pet::art::draw(renderer, scene, (w - scene.width) / 2, room.y + room.height - scene.height);
  if (pet_.stage == Stage::Egg) {
    const int wobble = pet_.eggTaps == 0 ? 0 : (pet_.eggTaps % 2 == 0 ? -8 : 8);
    pet::art::drawStanding(renderer, pet::art::egg(eggCracks(pet_)), w / 2 + wobble, ground + 14);
  } else {
    const auto& poop = pet::art::icon(Icon::Poop);
    for (int i = 0; i < pet_.poops && i < pet::kMaxPoops; ++i) {
      pet::art::drawStanding(renderer, poop, poopX(i, w), ground + kPoopDy[i]);
    }
    const Face face = currentFace();
    const auto& body = pet::art::pet(pet_.stage, face);
    pet::art::drawStanding(renderer, body, w / 2, ground);
    const int right = w / 2 + body.width / 2;
    const int top = ground - body.height;
    if (face == Face::Love) pet::art::drawCentered(renderer, pet::art::icon(Icon::Heart), right + 8, top + 30);
    if (face == Face::Sleepy) pet::art::zzz(renderer, right - 4, top + 24, 16);
  }
  drawBubble(room);
}

void PetActivity::drawPicker(const char* title, const char* hint, const std::vector<Button>& buttons) const {
  const int w = renderer.getScreenWidth();
  (void)buttons;
  renderer.drawText(kTitleFont, kMargin, 24, title, true, EpdFontFamily::BOLD);
  drawWrapped(kBodyFont, Rect{kMargin, 70, w - 2 * kMargin - 110, 80}, hint, false, 2);
  pet::art::drawStanding(renderer, pet::art::petSmall(pet_.stage, Face::Happy), w - kMargin - 52, 168);
}

void PetActivity::drawIcon(const Btn id, const int cx, const int cy, const int size) const {
  (void)size;
  const Icon icon = iconFor(id);
  if (icon != Icon::kIconCount) pet::art::drawCentered(renderer, pet::art::icon(icon), cx, cy);
}

void PetActivity::drawButton(const Button& button) const {
  const Rect& r = button.rect;
  const bool primary = button.id == Btn::Next || button.id == Btn::Again;
  constexpr int kRadius = 16;
  if (primary) {
    renderer.fillRoundedRect(r.x, r.y, r.width, r.height, kRadius, Color::Black);
  } else {
    renderer.fillRoundedRect(r.x, r.y, r.width, r.height, kRadius, Color::White);
    renderer.drawRoundedRect(r.x, r.y, r.width, r.height, 3, kRadius, true);
  }
  const char* text = label(button.id);
  const int lh = renderer.getLineHeight(kBodyFont);
  const int tw = renderer.getTextWidth(kBodyFont, text, EpdFontFamily::BOLD);
  const bool hasIcon = button.id <= Btn::Sleep || (button.id >= Btn::Math && button.id <= Btn::Riddle);
  if (!hasIcon) {
    renderer.drawText(kBodyFont, r.x + (r.width - tw) / 2, r.y + (r.height - lh) / 2, text, !primary,
                      EpdFontFamily::BOLD);
    return;
  }
  if (r.height <= kButtonH) {
    // Room buttons: icon left, label right.
    const Icon art = iconFor(button.id);
    const int icon = art == Icon::kIconCount ? 0 : pet::art::icon(art).width;
    const int gap = 14;
    const int total = icon + gap + tw;
    const int x0 = r.x + (r.width - total) / 2;
    drawIcon(button.id, x0 + icon / 2, r.y + r.height / 2, icon);
    renderer.drawText(kBodyFont, x0 + icon + gap, r.y + (r.height - lh) / 2, text, true, EpdFontFamily::BOLD);
    return;
  }
  // Menu tiles: the icon centred in the space above the label.
  const int iconArea = r.height - lh - 14;
  drawIcon(button.id, r.x + r.width / 2, r.y + iconArea / 2 + 4, iconArea);
  renderer.drawText(kBodyFont, r.x + (r.width - tw) / 2, r.y + r.height - lh - 14, text, true, EpdFontFamily::BOLD);
}

void PetActivity::drawPenalty() const {
  const int w = renderer.getScreenWidth();
  const char* name = displayName(pet_);
  renderer.drawText(kTitleFont, kMargin, 14, tr(STR_PET_PENALTY), true, EpdFontFamily::BOLD);
  char score[64];
  snprintf(score, sizeof(score), tr(STR_PET_SCORE), childGoals_, petGoals_, name);
  const int sw = renderer.getTextWidth(kBodyFont, score, EpdFontFamily::BOLD);
  renderer.drawText(kBodyFont, w - kMargin - sw, 18, score, true, EpdFontFamily::BOLD);

  // Kick dots: the child's row, then the pet's.
  const int lh = renderer.getLineHeight(kSmallFont);
  for (int row = 0; row < 2; ++row) {
    const int y = 84 + row * 30;
    renderer.drawText(kSmallFont, kMargin, y - lh / 2, row == 0 ? tr(STR_PET_YOU) : name);
    for (int i = 0; i < kKicks / 2; ++i) {
      const int cx = 150 + i * 34;
      const uint8_t result = kickResults_[i * 2 + row];
      if (result == 1) {
        pet::art::fillEllipse(renderer, cx, y, 11, 11, Color::Black);
      } else if (result == 2) {
        pet::art::ring(renderer, cx, y, 11, 11, 3);
        renderer.drawLine(cx - 6, y - 6, cx + 6, y + 6, 3, true);
        renderer.drawLine(cx + 6, y - 6, cx - 6, y + 6, 3, true);
      } else {
        pet::art::fillEllipse(renderer, cx, y, 11, 11, Color::LightGray);
      }
    }
  }

  const Rect goalRect{30, 140, w - 60, 196};
  const int goalBottom = goalRect.y + goalRect.height;
  pet::art::goal(renderer, goalRect.x, goalRect.y, goalRect.width, goalRect.height);
  renderer.fillRectDither(kMargin, goalBottom, w - 2 * kMargin, 5, Color::LightGray);
  const auto zoneX = [&](const int zone) { return goalRect.x + goalRect.width * (2 * zone + 1) / 6; };

  const int textY = goalBottom + 18;
  const Rect textRect{kMargin, textY, w - 2 * kMargin, renderer.getLineHeight(kTitleFont) * 2};
  if (kickPhase_ == Kick::Done) {
    const char* line = childGoals_ > petGoals_   ? tr(STR_PET_WON)
                       : childGoals_ < petGoals_ ? nullptr
                                                 : tr(STR_PET_DRAW);
    const std::string text = line ? std::string(line) : format(tr(STR_PET_LOST), name);
    const bool won = childGoals_ > petGoals_;
    pet::art::drawStanding(renderer, pet::art::petSmall(pet_.stage, won ? Face::Love : Face::Excited), w / 2,
                           goalBottom - 6);
    if (won) pet::art::drawStanding(renderer, pet::art::icon(Icon::Trophy), w / 2 - 120, goalBottom - 6);
    drawWrapped(kTitleFont, textRect, text, true, 2, EpdFontFamily::BOLD);
    return;
  }

  const bool childShoots = kick_ % 2 == 0;
  const bool result = kickPhase_ == Kick::Result;
  const int keeperZone = result ? keeper_ : 1;
  const int spotY = textY + 150;
  if (childShoots) {
    const Face face = result ? (scored_ ? Face::Sad : Face::Excited) : Face::Okay;
    pet::art::drawStanding(renderer, pet::art::petSmall(pet_.stage, face), zoneX(keeperZone), goalBottom - 6);
  } else {
    drawGloves(renderer, zoneX(keeperZone), goalBottom - 60);
    if (!result) {
      pet::art::drawStanding(renderer, pet::art::petSmall(pet_.stage, Face::Excited), w / 2 - 100, spotY + 40);
    }
  }
  if (!result) {
    pet::art::ball(renderer, w / 2, spotY, 24);
  } else if (scored_) {
    pet::art::ball(renderer, zoneX(shot_), goalRect.y + 60, 24);
  } else {
    pet::art::ball(renderer, zoneX(keeperZone) + 40, goalBottom - 120, 24);
  }

  std::string text;
  if (!result) {
    text = childShoots ? tr(STR_PET_SHOOT) : format(tr(STR_PET_DIVE), name);
  } else if (childShoots) {
    text = scored_ ? tr(STR_PET_GOAL) : format(tr(STR_PET_SAVED_BY), name);
  } else {
    text = scored_ ? format(tr(STR_PET_PET_SCORED), name) : tr(STR_PET_YOU_SAVED);
  }
  drawWrapped(kTitleFont, Rect{kMargin, textY + 4, w - 2 * kMargin, renderer.getLineHeight(kTitleFont) * 2}, text,
              true, 2, EpdFontFamily::BOLD);
}

void PetActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto buttons = layout();
  switch (screen_) {
    case Screen::Room:
      drawStatus();
      if (pet_.stage != Stage::Egg) drawNeeds();
      drawRoom();
      break;
    case Screen::Feed:
      drawPicker(tr(STR_PET_FEED_TITLE), tr(STR_PET_FEED_HINT), buttons);
      break;
    case Screen::Play:
      drawPicker(tr(STR_PET_PLAY_TITLE), tr(STR_PET_PLAY_HINT), buttons);
      break;
    case Screen::Penalty:
      drawPenalty();
      break;
  }
  for (const Button& button : buttons) {
    if (button.id == Btn::Creature || button.id == Btn::Egg ||
        (button.id >= Btn::Poop0 && button.id <= Btn::Poop2)) {
      continue;
    }
    drawButton(button);
  }
  // A clean (half) refresh on every new screen and now and then, fast otherwise.
  HalDisplay::RefreshMode mode = HalDisplay::FAST_REFRESH;
  if (firstRender_ || screen_ != lastRendered_ || ++fastRefreshes_ >= 12) {
    mode = HalDisplay::HALF_REFRESH;
    fastRefreshes_ = 0;
  }
  firstRender_ = false;
  lastRendered_ = screen_;
  renderer.displayBuffer(mode);
}

// ---------------------------------------------------------------------------
// Sleep screen

void PetSleepActivity::onEnter() {
  Activity::onEnter();
  pet::State s;
  pet::load(s);
  const int w = renderer.getScreenWidth();
  renderer.clearScreen();
  // The night scene with the pet (or its egg) asleep in its basket.
  const auto& scene = pet::sprites::kNight;
  pet::art::draw(renderer, scene, (w - scene.width) / 2, 0);
  const int bed = scene.height - 80;
  const int ground = scene.height;
  std::string title;
  if (s.stage == Stage::Egg) {
    pet::art::drawStanding(renderer, pet::art::egg(eggCracks(s)), w / 2, bed + 10);
    title = tr(STR_PET_EGG_SLEEP);
  } else {
    const auto& body = pet::art::pet(s.stage, Face::Asleep);
    pet::art::drawStanding(renderer, body, w / 2, bed);
    pet::art::zzz(renderer, w / 2 + body.width / 2 - 20, bed - body.height - 10, 22);
    title = format(tr(STR_PET_ASLEEP), displayName(s));
  }
  const int lh = renderer.getLineHeight(kTitleFont);
  const auto titleLines = renderer.wrappedText(kTitleFont, title.c_str(), w - 2 * kMargin, 2, EpdFontFamily::BOLD);
  int y = ground + 14;
  for (const std::string& line : titleLines) {
    renderer.drawCenteredText(kTitleFont, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += lh;
  }
  const auto hint = renderer.wrappedText(kBodyFont, tr(STR_PET_WAKE_HINT), w - 2 * kMargin, 2);
  y += 16;
  for (const std::string& line : hint) {
    renderer.drawCenteredText(kBodyFont, y, line.c_str());
    y += renderer.getLineHeight(kBodyFont);
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}
