#include "MaatjeActivity.h"

#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>
#include <esp_random.h>
#include <esp_wifi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "CrossPointSettings.h"
#include "HalStorage.h"
#include "MaatjeOffline.h"
#include "MaatjeSound.h"
#include "NetworkStartup.h"
#include "WifiCredentialStore.h"
#include "activities/apps/applab/AppLabProtocol.h"
#include "activities/apps/applab/AppLabStore.h"
#include "activities/apps/applab/GeminiJob.h"
#include "activities/apps/hermes/HermesJobs.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

#if MAATJE_PET
#include "activities/pet/PetArt.h"
#endif

namespace {

constexpr uint32_t kWifiConnectTimeoutMs = 20000;
constexpr uint32_t kRequestTimeoutMs = 90000;
constexpr uint8_t kMaxRecordSeconds = 15;
constexpr uint32_t kMinRecordingSamples = 16000 / 3;  // ~0.33 s
constexpr size_t kMaxTypedBytes = 400;
constexpr size_t kMaxChatLines = maatje::chats::kMaxLines;
constexpr int kGap = 12;  // >= 6 px between controls (AGENTS rule 14)
constexpr int kBigFont = NOTOSANS_18_FONT_ID;
constexpr int kBodyFont = NOTOSANS_16_FONT_ID;
constexpr int kButtonFont = NOTOSANS_16_FONT_ID;
constexpr int kSmallFont = UI_12_FONT_ID;
constexpr int kLabelFont = UI_10_FONT_ID;
constexpr int kTopButtonHeight = 40;  // the chat's Gesprekken / Nieuw buttons
constexpr int kChatFont = NOTOSANS_18_FONT_ID;  // chat bubbles: big enough for a young reader
constexpr const char* kChatsFolder = "/.crosspoint/maatje/chats";
constexpr const char* kChatsIndex = "/.crosspoint/maatje/chats/index.json";
constexpr size_t kMaxChatFileBytes = 64 * 1024;
constexpr size_t kMaxChatIndexBytes = 8 * 1024;

// Serial test hooks, consumed by the activity's loop (same task as the serial
// reader in main.cpp, so no locking).
bool injectedTapPending = false;
int injectedTapX = 0;
int injectedTapY = 0;
std::string injectedText;

// Pet firmware: the role line for Gemini and what the last visit earned.
std::string petRole;
MaatjeActivity::PetStats petStats;
int petStage = -1;  // pet::Stage; -1 = no pet look
std::string petName;

bool contains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

StrId rankName(const int rank) {
  static constexpr StrId kRanks[] = {StrId::STR_MAATJE_RANK_0, StrId::STR_MAATJE_RANK_1, StrId::STR_MAATJE_RANK_2,
                                     StrId::STR_MAATJE_RANK_3, StrId::STR_MAATJE_RANK_4, StrId::STR_MAATJE_RANK_5};
  return kRanks[std::max(0, std::min(5, rank))];
}

StrId topicName(const maatje::QuizTopic topic) {
  switch (topic) {
    case maatje::QuizTopic::German:
      return StrId::STR_MAATJE_GERMAN;
    case maatje::QuizTopic::Football:
      return StrId::STR_MAATJE_FOOTBALL;
    case maatje::QuizTopic::Facts:
      return StrId::STR_MAATJE_FACTS;
    case maatje::QuizTopic::Math:
    case maatje::QuizTopic::Count:
      break;
  }
  return StrId::STR_MAATJE_MATH;
}

constexpr StrId kThemes[] = {StrId::STR_MAATJE_THEME_FOOTBALL, StrId::STR_MAATJE_THEME_INK,
                             StrId::STR_MAATJE_THEME_SPACE, StrId::STR_MAATJE_THEME_DRAGON};

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle

void MaatjeActivity::injectTap(const int x, const int y) {
  injectedTapPending = true;
  injectedTapX = x;
  injectedTapY = y;
}

void MaatjeActivity::injectText(const std::string& text) { injectedText = text; }

void MaatjeActivity::setPetRole(const std::string& role) { petRole = role; }

void MaatjeActivity::setPetLook(const int stage, const std::string& name) {
  petStage = stage;
  petName = name;
}

bool MaatjeActivity::petLook() const {
#if MAATJE_PET
  return launch_ == Launch::Pet && petStage > static_cast<int>(pet::Stage::Egg);
#else
  return false;
#endif
}

// Who answers in the chat: the pet's name on a pet visit, else Maatje.
const char* MaatjeActivity::speakerName() const {
  return petLook() && !petName.empty() ? petName.c_str() : tr(STR_MAATJE_TITLE);
}

namespace {
std::string chatPath(const uint32_t id) {
  char path[64];
  snprintf(path, sizeof(path), "%s/%u.json", kChatsFolder, static_cast<unsigned>(id));
  return path;
}

bool writeText(const char* path, const std::string& text) {
  if (Storage.writeFile(path, String(text.c_str()))) return true;
  LOG_ERR("MAATJE", "Cannot write %s", path);
  return false;
}
}  // namespace

void MaatjeActivity::loadChats() {
  namespace chats = maatje::chats;
  Storage.ensureDirectoryExists(kChatsFolder);
  chats::Index index;
  std::string json;
  const bool haveIndex = Storage.exists(kChatsIndex) &&
                         Storage.readFileToString("MAATJE", kChatsIndex, kMaxChatIndexBytes, json) &&
                         chats::parseIndex(json, index);
  chats::Conversation open;
  if (!haveIndex) {
    // First start with conversations: the single chat so far becomes the first.
    if (!store_.history.empty()) {
      open.lines = store_.history;
      open.context = store_.history;
      index.current = index.next++;
      chats::touch(index, index.current, open);
      writeText(chatPath(index.current).c_str(), chats::serializeConversation(open));
    }
    writeText(kChatsIndex, chats::serializeIndex(index));
  } else if (index.current != 0) {
    json.clear();
    if (!Storage.readFileToString("MAATJE", chatPath(index.current).c_str(), kMaxChatFileBytes, json) ||
        !chats::parseConversation(json, open)) {
      LOG_ERR("MAATJE", "Conversation %u unreadable, starting a new one", static_cast<unsigned>(index.current));
      open = chats::Conversation{};
      index.current = 0;
    }
  }
  RenderLock lock(*this);
  chatIndex_ = std::move(index);
  chat_.clear();
  for (const maatje::Turn& line : open.lines) chat_.push_back(ChatLine{line.fromChild, line.text});
  store_.history.clear();
  for (const maatje::Turn& turn : open.context) store_.addHistory(turn.fromChild, turn.text);
  chatScroll_ = 0;
}

void MaatjeActivity::saveConversation() {
  namespace chats = maatje::chats;
  if (chat_.empty()) return;
  chats::Conversation conversation;
  for (const ChatLine& line : chat_) conversation.lines.push_back(maatje::Turn{line.fromChild, line.text});
  conversation.context = store_.history;
  std::vector<uint32_t> dropped;
  {
    RenderLock lock(*this);
    if (chatIndex_.current == 0) chatIndex_.current = chatIndex_.next++;
    dropped = chats::touch(chatIndex_, chatIndex_.current, conversation);
  }
  writeText(chatPath(chatIndex_.current).c_str(), chats::serializeConversation(conversation));
  for (const uint32_t id : dropped) Storage.remove(chatPath(id).c_str());
  writeText(kChatsIndex, chats::serializeIndex(chatIndex_));
}

void MaatjeActivity::openConversation(const uint32_t id) {
  namespace chats = maatje::chats;
  if (id != chatIndex_.current) {
    chats::Conversation conversation;
    std::string json;
    if (!Storage.readFileToString("MAATJE", chatPath(id).c_str(), kMaxChatFileBytes, json) ||
        !chats::parseConversation(json, conversation)) {
      LOG_ERR("MAATJE", "Conversation %u unreadable", static_cast<unsigned>(id));
      return;
    }
    RenderLock lock(*this);
    chatIndex_.current = id;
    chat_.clear();
    for (const maatje::Turn& line : conversation.lines) chat_.push_back(ChatLine{line.fromChild, line.text});
    store_.history.clear();
    for (const maatje::Turn& turn : conversation.context) store_.addHistory(turn.fromChild, turn.text);
    lock.unlock();
    writeText(kChatsIndex, chats::serializeIndex(chatIndex_));
    store_.save();
    LOG_INF("MAATJE", "Opened conversation %u", static_cast<unsigned>(id));
  }
  openChat();
}

void MaatjeActivity::newConversation() {
  {
    RenderLock lock(*this);
    chatIndex_.current = 0;
    chat_.clear();
    store_.history.clear();
  }
  writeText(kChatsIndex, maatje::chats::serializeIndex(chatIndex_));
  store_.save();
  LOG_INF("MAATJE", "New conversation");
  openChat();
}

void MaatjeActivity::deleteConversation(const uint32_t id) {
  Storage.remove(chatPath(id).c_str());
  RenderLock lock(*this);
  const bool wasOpen = chatIndex_.current == id;
  maatje::chats::remove(chatIndex_, id);
  if (wasOpen) {
    chat_.clear();
    store_.history.clear();
  }
  deleteArmed_ = 0;
  chatsFirst_ = std::max(0, std::min(chatsFirst_, static_cast<int>(chatIndex_.list.size()) - 1));
  lock.unlock();
  writeText(kChatsIndex, maatje::chats::serializeIndex(chatIndex_));
  if (wasOpen) store_.save();
  LOG_INF("MAATJE", "Deleted conversation %u", static_cast<unsigned>(id));
  requestUpdate();
}

void MaatjeActivity::openChatList() {
  RenderLock lock(*this);
  screen_ = Screen::Chats;
  error_.clear();
  deleteArmed_ = 0;
  chatsFirst_ = 0;
  lock.unlock();
  requestUpdate();
}

int MaatjeActivity::chatListRows() const {
  int rows = 0;
  for (const Button& b : layout()) {
    if (b.id >= Btn::Row0 && b.id <= Btn::Row5) ++rows;
  }
  return std::max(1, rows);
}

MaatjeActivity::PetStats MaatjeActivity::takePetStats() {
  const PetStats stats = petStats;
  petStats = PetStats{};
  return stats;
}

void MaatjeActivity::onEnter() {
  Activity::onEnter();
  APPLAB_STORE.loadFromFile();
  store_.load();
  if (launch_ == Launch::Pet) store_.petRole = petRole;
  loadChats();
  lastTickMs_ = millis();
  if (launch_ == Launch::PushToTalk) beginPushToTalk();
  switch (start_) {
    case Start::Home:
      break;
    case Start::Chat:
      openChat();
      break;
    case Start::Talk:
      beginPushToTalk();
      break;
    case Start::Joke:
      openChat();
      press(Btn::Joke);
      break;
    case Start::Riddle:
      openChat();
      press(Btn::Riddle);
      break;
    case Start::German:
      startQuiz(maatje::QuizTopic::German);
      break;
    case Start::Football:
      startQuiz(maatje::QuizTopic::Football);
      break;
    case Start::Math:
      startQuiz(maatje::QuizTopic::Math);
      break;
    case Start::Facts:
      startQuiz(maatje::QuizTopic::Facts);
      break;
    case Start::Story: {
      RenderLock lock(*this);
      screen_ = Screen::StoryPick;
      break;
    }
  }
  requestUpdate();
}

void MaatjeActivity::beginPushToTalk() {
  // Swallow the release that ends this hold even if recording can't start.
  pushToTalk_ = true;
  if (phase_ != Phase::Idle) return;
  if (screen_ != Screen::Chat) openChat();
  toggleRecording();
}

void MaatjeActivity::onExit() {
  releaseWork();
  // The kept-open Gemini connection holds ~50 KB of TLS buffers: give them back.
  applab::dropGeminiConnection();
  phase_ = Phase::Idle;
  // A pet visit leaves Wi-Fi on for the next one; the pet keeps it while the
  // device is awake and deep sleep turns it off.
  if (launch_ != Launch::Pet) teardownWifi();
  store_.save();
  Activity::onExit();
}

void MaatjeActivity::loop() {
  // A pet visit ends when its screen would go back to Maatje's home.
  if (launch_ == Launch::Pet && screen_ == Screen::Home && phase_ == Phase::Idle && !pushToTalk_) {
    if (!finishing_) {
      finishing_ = true;
      finish();
    }
    return;
  }
  pollJob();
  pollWifi();
  if (rec_ && rec_->state != hermes::JobState::Running) finishRecording();
  handleInjected();
  handleButtons();
  handleTouch();

  if (phase_ == Phase::Thinking || phase_ == Phase::Recording) {
    const uint32_t now = millis();
    const uint32_t interval = phase_ == Phase::Recording ? 1000 : 3000;
    if (now - lastTickMs_ >= interval) {
      lastTickMs_ = now;
      requestUpdate();
    }
  }
}

// ---------------------------------------------------------------------------
// Input

void MaatjeActivity::handleInjected() {
  if (injectedTapPending) {
    injectedTapPending = false;
    if (injectedTapX < 0) {
      // Test hook: MAATJE_TAP -1 -1 lists the buttons on this screen (id, centre).
      for (const Button& b : layout()) {
        LOG_INF("MAATJE", "BTN screen=%d phase=%d id=%d x=%d y=%d", static_cast<int>(screen_),
                static_cast<int>(phase_), static_cast<int>(b.id), b.rect.x + b.rect.width / 2,
                b.rect.y + b.rect.height / 2);
      }
      LOG_INF("MAATJE", "BTN end screen=%d phase=%d", static_cast<int>(screen_), static_cast<int>(phase_));
    } else {
      LOG_INF("MAATJE", "Injected tap %d,%d", injectedTapX, injectedTapY);
      tap(injectedTapX, injectedTapY);
    }
  }
  if (!injectedText.empty() && phase_ == Phase::Idle) {
    std::string text;
    text.swap(injectedText);
    if (screen_ != Screen::Chat) openChat();
    sendChatText(text, text);
  }
}

void MaatjeActivity::handleButtons() {
  using Button = MappedInputManager::Button;
  if (pushToTalk_) {
    // Releasing the AI (power) button ends the clip; the release itself is
    // consumed here so it never doubles as a Confirm click.
    if (!mappedInput.isPressed(Button::Power)) {
      pushToTalk_ = false;
      if (phase_ == Phase::Recording && rec_) rec_->stop = true;
    }
    return;
  }
  if (mappedInput.wasReleased(Button::Back)) {
    if (phase_ != Phase::Idle) {
      cancelWork();
      return;
    }
    if (screen_ == Screen::Chats) {
      openChat();
    } else if (screen_ != Screen::Home) {
      goHome();
    } else if (launch_ == Launch::PushToTalk || launch_ == Launch::Pet) {
      finish();
    } else {
      activityManager.goToApps();
    }
    return;
  }
  if (phase_ != Phase::Idle) return;
  if (mappedInput.wasReleased(Button::Confirm)) {
    if (screen_ == Screen::Quiz && answered_ >= 0) {
      nextQuestion();
    } else if (screen_ == Screen::Chat) {
      openKeyboard();
    }
    return;
  }
  const bool back = mappedInput.wasReleased(Button::PageBack) || mappedInput.wasReleased(Button::Up) ||
                    mappedInput.wasReleased(Button::Left);
  const bool forward = mappedInput.wasReleased(Button::PageForward) || mappedInput.wasReleased(Button::Down) ||
                       mappedInput.wasReleased(Button::Right);
  if (screen_ == Screen::Chat) {
    if (back) scrollChat(chatPage_);
    if (forward) scrollChat(-chatPage_);
  } else if (screen_ == Screen::Chats) {
    if (back) scrollChat(-1);
    if (forward) scrollChat(1);
  }
}

void MaatjeActivity::handleTouch() {
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    tap(x, y);
    return;
  }
  if (screen_ != Screen::Chat && screen_ != Screen::Chats) return;
  const auto swipe = mappedInput.wasSwipe();
  // Swiping down shows what is above: older lines, or earlier conversations.
  const int step = screen_ == Screen::Chat ? chatPage_ : -1;
  if (swipe == MappedInputManager::SwipeDir::Down) {
    scrollChat(step);
  } else if (swipe == MappedInputManager::SwipeDir::Up) {
    scrollChat(-step);
  }
}

void MaatjeActivity::tap(const int x, const int y) {
  if (!celebrate_.empty()) {
    RenderLock lock(*this);
    celebrate_.clear();
  }
  for (const Button& button : layout()) {
    if (contains(button.rect, x, y)) {
      press(button.id);
      return;
    }
  }
  if (deleteArmed_ != 0) {
    RenderLock lock(*this);
    deleteArmed_ = 0;
    lock.unlock();
    requestUpdate();
  }
}

void MaatjeActivity::press(const Btn id) {
  // Talk doubles as Stop while recording and Cancel while thinking.
  if (phase_ != Phase::Idle) {
    if (id == Btn::Talk) {
      if (phase_ == Phase::Recording) {
        if (rec_) rec_->stop = true;
      } else {
        cancelWork();
      }
    }
    return;
  }
  if (store_.sound) maatje::playTune(maatje::Tune::Tap);
  const bool deleteButton = id >= Btn::Del0 && id <= Btn::Del5;
  if (!deleteButton && deleteArmed_ != 0) {
    RenderLock lock(*this);
    deleteArmed_ = 0;
  }
  if (id >= Btn::Row0 && id <= Btn::Del5) {
    const int slot = deleteButton ? static_cast<int>(id) - static_cast<int>(Btn::Del0)
                                  : static_cast<int>(id) - static_cast<int>(Btn::Row0);
    const size_t i = static_cast<size_t>(chatsFirst_ + slot);
    if (i >= chatIndex_.list.size()) return;
    const uint32_t chatId = chatIndex_.list[i].id;
    if (!deleteButton) {
      openConversation(chatId);
    } else if (deleteArmed_ == chatId) {
      deleteConversation(chatId);
    } else {
      RenderLock lock(*this);
      deleteArmed_ = chatId;
      lock.unlock();
      requestUpdate();
    }
    return;
  }
  switch (id) {
    case Btn::Chats:
      openChatList();
      break;
    case Btn::NewChat:
      newConversation();
      break;
    case Btn::Row0:
    case Btn::Row1:
    case Btn::Row2:
    case Btn::Row3:
    case Btn::Row4:
    case Btn::Row5:
    case Btn::Del0:
    case Btn::Del1:
    case Btn::Del2:
    case Btn::Del3:
    case Btn::Del4:
    case Btn::Del5:
      break;
    case Btn::TileChat:
      openChat();
      break;
    case Btn::TileGerman:
      startQuiz(maatje::QuizTopic::German);
      break;
    case Btn::TileFootball:
      startQuiz(maatje::QuizTopic::Football);
      break;
    case Btn::TileMath:
      startQuiz(maatje::QuizTopic::Math);
      break;
    case Btn::TileFacts:
      startQuiz(maatje::QuizTopic::Facts);
      break;
    case Btn::TileStory: {
      RenderLock lock(*this);
      error_.clear();
      screen_ = Screen::StoryPick;
      lock.unlock();
      requestUpdate();
      break;
    }
    case Btn::Talk:
      toggleRecording();
      break;
    case Btn::Type:
      openKeyboard();
      break;
    case Btn::Joke:
      if (!online()) {
        tellOffline(OfflineChat::Joke);
        break;
      }
      offlineChat_ = OfflineChat::Joke;
      sendChatText(tr(STR_MAATJE_ASK_JOKE), "Vertel me een grappige mop voor kinderen.");
      break;
    case Btn::Riddle:
      if (!online()) {
        tellOffline(OfflineChat::Riddle);
        break;
      }
      offlineChat_ = OfflineChat::Riddle;
      sendChatText(tr(STR_MAATJE_ASK_RIDDLE),
                   "Geef me een raadsel. Vertel het antwoord nog niet, dat vraag ik straks.");
      break;
    case Btn::Choice0:
    case Btn::Choice1:
    case Btn::Choice2:
    case Btn::Choice3: {
      const int choice = static_cast<int>(id) - static_cast<int>(Btn::Choice0);
      if (screen_ == Screen::Quiz) {
        answer(choice);
      } else if (screen_ == Screen::Story) {
        chooseStory(choice);
      }
      break;
    }
    case Btn::Next:
      nextQuestion();
      break;
    case Btn::Again:
      if (screen_ == Screen::QuizDone) {
        startQuiz(topic_);
      } else {
        RenderLock lock(*this);
        screen_ = Screen::StoryPick;
        lock.unlock();
        requestUpdate();
      }
      break;
    case Btn::Menu:
      goHome();
      break;
    case Btn::Retry:
      if (!lastBody_.empty()) send(lastRequest_, lastBody_);
      break;
    case Btn::Theme0:
    case Btn::Theme1:
    case Btn::Theme2:
    case Btn::Theme3:
      startStory(static_cast<int>(id) - static_cast<int>(Btn::Theme0));
      break;
    case Btn::Sound: {
      RenderLock lock(*this);
      store_.sound = !store_.sound;
      lock.unlock();
      store_.save();
      requestUpdate();
      break;
    }
  }
}

void MaatjeActivity::scrollChat(const int amount) {
  RenderLock lock(*this);
  if (screen_ == Screen::Chats) {
    // `amount` pages through the conversation list.
    const int rows = chatListRows();
    const int count = static_cast<int>(chatIndex_.list.size());
    const int next = std::max(0, std::min(chatsFirst_ + amount * rows, std::max(0, count - 1)));
    if (next == chatsFirst_ || next >= count) return;
    chatsFirst_ = next;
  } else {
    // `amount` is in pixels up from the newest line.
    const int next = std::max(0, chatScroll_ + amount);
    if (next == chatScroll_) return;
    chatScroll_ = next;  // render() clamps to the top
  }
  lock.unlock();
  requestUpdate();
}

// ---------------------------------------------------------------------------
// Flows

void MaatjeActivity::goHome() {
  RenderLock lock(*this);
  screen_ = Screen::Home;
  error_.clear();
  lock.unlock();
  requestUpdate();
}

void MaatjeActivity::openChat() {
  RenderLock lock(*this);
  screen_ = Screen::Chat;
  error_.clear();
  chatScroll_ = 0;
  lock.unlock();
  requestUpdate();
}

void MaatjeActivity::openKeyboard() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        std::string text = std::get<KeyboardResult>(result.data).text;
        const size_t first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return;
        text = text.substr(first);
        text.erase(text.find_last_not_of(" \t\r\n") + 1);
        sendChatText(text, text);
      },
      tr(STR_MAATJE_TITLE), std::string(), kMaxTypedBytes, InputType::Text);
}

void MaatjeActivity::sendChatText(const std::string& shown, const std::string& prompt) {
  if (!APPLAB_STORE.hasKey()) {
    fail(tr(STR_MAATJE_ERR_NO_KEY));
    return;
  }
  {
    RenderLock lock(*this);
    chat_.push_back(ChatLine{true, shown});
    if (chat_.size() > kMaxChatLines) chat_.erase(chat_.begin());
    chatScroll_ = 0;
  }
  const std::string body = maatje::buildChatBody(store_.context(), store_.history, prompt);
  store_.addHistory(true, prompt);
  saveConversation();
  send(Request::Chat, body);
}

void MaatjeActivity::toggleRecording() {
  if (phase_ == Phase::Recording) {
    if (rec_) rec_->stop = true;
    return;
  }
  if (phase_ != Phase::Idle) return;
  if (!APPLAB_STORE.hasKey()) {
    fail(tr(STR_MAATJE_ERR_NO_KEY));
    return;
  }
  if (!hermes::micAvailable()) {
    fail(tr(STR_HERMES_ERR_NO_MIC));
    return;
  }
  if (hermes::micBusy()) return;
  rec_ = hermes::RecordJob::create(kMaxRecordSeconds);
  if (!rec_) {
    fail(tr(STR_HERMES_ERR_MEMORY));
    return;
  }
  if (!hermes::startRecordJob(rec_)) {
    rec_->release();
    rec_ = nullptr;
    fail(tr(STR_HERMES_ERR_MIC));
    return;
  }
  discardRecording_ = false;
  RenderLock lock(*this);
  phase_ = Phase::Recording;
  phaseStartedMs_ = millis();
  lastTickMs_ = phaseStartedMs_;
  lock.unlock();
  requestUpdate();
}

void MaatjeActivity::finishRecording() {
  hermes::RecordJob* rec = rec_;
  rec_ = nullptr;
  {
    RenderLock lock(*this);
    phase_ = Phase::Idle;
  }
  if (discardRecording_ || rec->state == hermes::JobState::Failed) {
    if (!discardRecording_) fail(tr(STR_HERMES_ERR_MIC));
    rec->release();
    requestUpdate();
    return;
  }
  if (rec->samples < kMinRecordingSamples) {
    rec->release();
    fail(tr(STR_HERMES_ERR_HEARD_NOTHING));
    return;
  }
  const size_t wavBytes = rec->finalizeWav();
  std::string body =
      maatje::buildChatBody(store_.context(), store_.history, std::string(), rec->buffer.get(), wavBytes);
  rec->release();
  LOG_INF("MAATJE", "Voice clip %u bytes, request %u bytes", static_cast<unsigned>(wavBytes),
          static_cast<unsigned>(body.size()));
  send(Request::Chat, std::move(body));
}

void MaatjeActivity::startQuiz(const maatje::QuizTopic topic) {
  {
    RenderLock lock(*this);
    topic_ = topic;
    questions_.clear();
    questionIndex_ = 0;
    answered_ = -1;
    correct_ = 0;
    roundStars_ = 0;
    error_.clear();
    screen_ = Screen::Quiz;
  }
  const int level = store_.level[static_cast<int>(topic)];
  if (topic == maatje::QuizTopic::Math) {
    auto round = maatje::makeMathRound(level, esp_random());
    RenderLock lock(*this);
    questions_ = std::move(round);
    lock.unlock();
    requestUpdate();
    return;
  }
  // No internet right now: play from the device instead of making the child wait.
  if (!online() && startOfflineQuiz()) return;
  if (!APPLAB_STORE.hasKey()) {
    fail(tr(STR_MAATJE_ERR_NO_KEY));
    return;
  }
  send(Request::Quiz,
       maatje::buildQuizBody(store_.context(), topic, level, store_.recent[static_cast<int>(topic)]));
}

void MaatjeActivity::answer(const int choice) {
  if (answered_ >= 0 || questionIndex_ >= static_cast<int>(questions_.size())) return;
  const maatje::QuizQuestion& q = questions_[static_cast<size_t>(questionIndex_)];
  if (choice < 0 || choice >= static_cast<int>(q.choices.size())) return;
  const bool right = choice == q.answer;
  {
    RenderLock lock(*this);
    answered_ = choice;
    if (right) {
      ++correct_;
      ++roundStars_;
    }
  }
  if (right) addStars(1);
  if (store_.sound) maatje::playTune(right ? maatje::Tune::Correct : maatje::Tune::Wrong);
  requestUpdate();
}

void MaatjeActivity::nextQuestion() {
  if (answered_ < 0) return;
  const int total = static_cast<int>(questions_.size());
  if (questionIndex_ + 1 < total) {
    RenderLock lock(*this);
    ++questionIndex_;
    answered_ = -1;
    lock.unlock();
    requestUpdate();
    return;
  }
  for (const maatje::QuizQuestion& q : questions_) {
    if (topic_ != maatje::QuizTopic::Math) store_.addRecent(topic_, q.question);
  }
  store_.finishRound(topic_, correct_, total);
  ++petStats.rounds;
  if (correct_ == total) {
    RenderLock lock(*this);
    roundStars_ += 2;  // perfect-round bonus
    lock.unlock();
    addStars(2);
  }
  store_.save();
  if (store_.sound) maatje::playTune(maatje::Tune::Fanfare);
  RenderLock lock(*this);
  screen_ = Screen::QuizDone;
  lock.unlock();
  requestUpdate();
}

void MaatjeActivity::startStory(const int theme) {
  if (!APPLAB_STORE.hasKey()) {
    fail(tr(STR_MAATJE_ERR_NO_KEY));
    return;
  }
  {
    RenderLock lock(*this);
    storyTurns_.clear();
    storyTurns_.push_back(maatje::Turn{true, I18N.get(kThemes[std::max(0, std::min(3, theme))])});
    page_ = maatje::StoryPage{};
    storyPages_ = 0;
    error_.clear();
    screen_ = Screen::Story;
  }
  send(Request::Story, maatje::buildStoryBody(store_.context(), storyTurns_, storyPages_));
}

void MaatjeActivity::chooseStory(const int choice) {
  if (page_.ended || choice < 0 || choice >= static_cast<int>(page_.choices.size())) return;
  {
    RenderLock lock(*this);
    storyTurns_.push_back(maatje::Turn{true, page_.choices[static_cast<size_t>(choice)]});
  }
  send(Request::Story, maatje::buildStoryBody(store_.context(), storyTurns_, storyPages_));
}

void MaatjeActivity::addStars(const int stars) {
  const int before = store_.rank();
  petStats.stars += stars;
  RenderLock lock(*this);
  store_.stars += static_cast<uint32_t>(stars);
  if (store_.rank() > before) {
    char buffer[96];
    snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_NEW_RANK), I18N.get(rankName(store_.rank())));
    celebrate_ = buffer;
  }
}

// ---------------------------------------------------------------------------
// Requests

void MaatjeActivity::send(const Request kind, std::string body) {
  if (phase_ != Phase::Idle) return;
  lastRequest_ = kind;
  lastBody_ = body;
  request_ = kind;
  pendingBody_ = std::move(body);
  {
    RenderLock lock(*this);
    error_.clear();
  }
  if (ensureWifi()) dispatch();
}

void MaatjeActivity::dispatch() {
  applab::GeminiJob* job = applab::GeminiJob::create();
  if (!job) {
    LOG_ERR("MAATJE", "OOM: GeminiJob");
    RenderLock lock(*this);
    phase_ = Phase::Idle;
    lock.unlock();
    fail(tr(STR_HERMES_ERR_MEMORY));
    return;
  }
  job->url = applab::endpointFor(APPLAB_STORE.model);
  job->apiKey = APPLAB_STORE.geminiKey;
  job->body = std::move(pendingBody_);
  pendingBody_.clear();
  job->timeoutMs = kRequestTimeoutMs;
  if (!applab::startGeminiJob(job)) {
    job->release();
    RenderLock lock(*this);
    phase_ = Phase::Idle;
    lock.unlock();
    fail(tr(STR_HERMES_ERR_MEMORY));
    return;
  }
  job_ = job;
  RenderLock lock(*this);
  phase_ = Phase::Thinking;
  phaseStartedMs_ = millis();
  lastTickMs_ = phaseStartedMs_;
  lock.unlock();
  requestUpdate();
}

void MaatjeActivity::pollJob() {
  if (!job_ || job_->state == applab::GeminiJob::State::Running) return;
  applab::GeminiJob* job = job_;
  job_ = nullptr;
  const Request kind = request_;
  request_ = Request::None;
  {
    RenderLock lock(*this);
    phase_ = Phase::Idle;
  }
  if (SETTINGS.bluetoothEnabled) teardownWifi();  // give the radio back to BLE

  if (job->state != applab::GeminiJob::State::Done) {
    fail(job->error == applab::GeminiJob::Error::Cancelled ? tr(STR_HERMES_ERR_CANCELLED)
                                                           : tr(STR_HERMES_ERR_UNREACHABLE));
    job->release();
    return;
  }
  std::string text;
  std::string message;
  const auto result = maatje::extractText(job->reply, text, message);
  const int status = job->httpStatus;
  job->release();
  if (result != maatje::ParseResult::Ok) {
    LOG_ERR("MAATJE", "Gemini reply not usable: http=%d result=%u %s", status, static_cast<unsigned>(result),
            message.c_str());
    if (result == maatje::ParseResult::Blocked) {
      fail(tr(STR_MAATJE_ERR_BLOCKED));
    } else if (status == 400 || status == 401 || status == 403) {
      fail(tr(STR_MAATJE_ERR_KEY));
    } else {
      fail(tr(STR_MAATJE_ERR_REPLY));
    }
    return;
  }
  onReply(kind, text);
}

void MaatjeActivity::onReply(const Request kind, const std::string& text) {
  switch (kind) {
    case Request::Chat: {
      maatje::ChatReply reply;
      if (!maatje::parseChat(text, reply)) {
        fail(tr(STR_MAATJE_ERR_REPLY));
        return;
      }
      // A voice turn has no text in the history yet: store what Gemini heard.
      const bool voice = store_.history.empty() || !store_.history.back().fromChild;
      {
        RenderLock lock(*this);
        if (voice && !reply.heard.empty()) chat_.push_back(ChatLine{true, reply.heard});
        chat_.push_back(ChatLine{false, reply.reply});
        while (chat_.size() > kMaxChatLines) chat_.erase(chat_.begin());
        chatScroll_ = 0;
        if (!reply.name.empty()) store_.name = reply.name;
      }
      if (voice && !reply.heard.empty()) store_.addHistory(true, reply.heard);
      store_.addHistory(false, reply.reply);
      if (!reply.remember.empty()) store_.rememberFact(reply.remember);
      store_.save();
      saveConversation();
      ++petStats.chats;
      offlineChat_ = OfflineChat::None;
      if (store_.sound) maatje::playTune(maatje::Tune::Tap);
      break;
    }
    case Request::Quiz: {
      std::vector<maatje::QuizQuestion> questions;
      if (!maatje::parseQuiz(text, questions)) {
        fail(tr(STR_MAATJE_ERR_REPLY));
        return;
      }
      maatje::shuffleChoices(questions, esp_random());
      cacheQuizRound(questions);
      RenderLock lock(*this);
      questions_ = std::move(questions);
      questionIndex_ = 0;
      answered_ = -1;
      break;
    }
    case Request::Story: {
      maatje::StoryPage page;
      if (!maatje::parseStory(text, page)) {
        fail(tr(STR_MAATJE_ERR_REPLY));
        return;
      }
      const bool ended = page.ended;
      {
        RenderLock lock(*this);
        storyTurns_.push_back(maatje::Turn{false, page.text});
        page_ = std::move(page);
        ++storyPages_;
      }
      if (ended) {
        ++petStats.stories;
        ++store_.storiesFinished;
        addStars(3);
        store_.save();
        if (store_.sound) maatje::playTune(maatje::Tune::Fanfare);
      }
      break;
    }
    case Request::None:
      break;
  }
  requestUpdate();
}

void MaatjeActivity::fail(const std::string& message) {
  // An online quiz round or joke that didn't work: play an offline one instead.
  if (screen_ == Screen::Quiz && questions_.empty() && startOfflineQuiz()) return;
  if (offlineChat_ != OfflineChat::None) {
    const OfflineChat kind = offlineChat_;
    offlineChat_ = OfflineChat::None;
    tellOffline(kind);
    return;
  }
  RenderLock lock(*this);
  if (screen_ == Screen::Chat || screen_ == Screen::Home) {
    // Chat and Home show problems as a Maatje line in the chat.
    if (screen_ == Screen::Home) screen_ = Screen::Chat;
    chat_.push_back(ChatLine{false, message});
    while (chat_.size() > kMaxChatLines) chat_.erase(chat_.begin());
    chatScroll_ = 0;
  } else {
    error_ = message;
  }
  lock.unlock();
  requestUpdate();
}

// ---------------------------------------------------------------------------
// Offline play

bool MaatjeActivity::online() const { return APPLAB_STORE.hasKey() && WiFi.status() == WL_CONNECTED; }

namespace {
std::string quizCachePath(const maatje::QuizTopic topic) {
  return std::string(MaatjeStore::kFolder) + "/quiz" + std::to_string(static_cast<int>(topic)) + ".json";
}
constexpr size_t kMaxQuizCacheBytes = 24 * 1024;
}  // namespace

bool MaatjeActivity::startOfflineQuiz() {
  const int level = store_.level[static_cast<int>(topic_)];
  std::vector<maatje::QuizQuestion> round;
  std::string cache;
  const std::string path = quizCachePath(topic_);
  if (Storage.exists(path.c_str())) Storage.readFileToString("MAATJE", path, kMaxQuizCacheBytes, cache);
  if (topic_ == maatje::QuizTopic::German) {
    // Mostly the built-in word list; now and then a round Gemini made earlier.
    if (esp_random() % 3 != 0 || !maatje::offline::pickFromCache(cache, esp_random(), round)) {
      round = maatje::offline::makeGermanRound(level, esp_random());
    }
  } else if (topic_ == maatje::QuizTopic::Math) {
    round = maatje::makeMathRound(level, esp_random());
  } else if (!maatje::offline::pickFromCache(cache, esp_random(), round)) {
    return false;  // Football and Fun facts need at least one earlier online round
  }
  if (round.empty()) return false;
  LOG_INF("MAATJE", "Offline quiz round, topic %d", static_cast<int>(topic_));
  RenderLock lock(*this);
  questions_ = std::move(round);
  questionIndex_ = 0;
  answered_ = -1;
  error_.clear();
  lock.unlock();
  requestUpdate();
  return true;
}

void MaatjeActivity::cacheQuizRound(const std::vector<maatje::QuizQuestion>& round) {
  if (topic_ == maatje::QuizTopic::Math || round.empty()) return;
  const std::string path = quizCachePath(topic_);
  std::string cache;
  if (Storage.exists(path.c_str())) Storage.readFileToString("MAATJE", path, kMaxQuizCacheBytes, cache);
  const std::string updated = maatje::offline::addToCache(cache, round);
  if (!Storage.writeFile(path.c_str(), String(updated.c_str()))) LOG_ERR("MAATJE", "Cannot write the quiz cache");
}

void MaatjeActivity::tellOffline(const OfflineChat kind) {
  const std::string line = kind == OfflineChat::Joke ? std::string(maatje::offline::joke(esp_random()))
                                                     : maatje::offline::riddle(esp_random());
  RenderLock lock(*this);
  screen_ = Screen::Chat;
  const std::string asked = kind == OfflineChat::Joke ? tr(STR_MAATJE_ASK_JOKE) : tr(STR_MAATJE_ASK_RIDDLE);
  // After a failed online try the child's question is already in the chat.
  if (chat_.empty() || !chat_.back().fromChild || chat_.back().text != asked) chat_.push_back(ChatLine{true, asked});
  chat_.push_back(ChatLine{false, line});
  while (chat_.size() > kMaxChatLines) chat_.erase(chat_.begin());
  chatScroll_ = 0;
  error_.clear();
  lock.unlock();
  saveConversation();
  ++petStats.chats;
  if (store_.sound) maatje::playTune(maatje::Tune::Tap);
  requestUpdate();
}

void MaatjeActivity::releaseWork() {
  if (rec_) {
    discardRecording_ = true;
    rec_->stop = true;
    rec_->release();
    rec_ = nullptr;
  }
  if (job_) {
    job_->cancel = true;
    job_->release();
    job_ = nullptr;
  }
  request_ = Request::None;
  pendingBody_.clear();
}

void MaatjeActivity::cancelWork() {
  releaseWork();
  offlineChat_ = OfflineChat::None;
  {
    RenderLock lock(*this);
    phase_ = Phase::Idle;
    // An unanswered quiz or story has nothing to show: back to the menu.
    if ((screen_ == Screen::Quiz && questions_.empty()) || (screen_ == Screen::Story && page_.text.empty())) {
      screen_ = Screen::Home;
    }
  }
  if (SETTINGS.bluetoothEnabled) teardownWifi();
  requestUpdate();
}

// ---------------------------------------------------------------------------
// Wi-Fi (same approach as the Hermes chat)

bool MaatjeActivity::ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  wifiRetried_ = false;
  if (launch_ == Launch::Pet && (WiFi.getMode() & WIFI_MODE_STA)) {
    // The pet started joining in the background (PetActivity::startWifi):
    // wait for that instead of restarting the radio.
    waitForWifi();
    return false;
  }
  if (WIFI_STORE.getCredentialCount() == 0) WIFI_STORE.loadFromFile();
  if (WIFI_STORE.getCredentialCount() == 0) {
    openWifiPicker();
    return false;
  }
  if (!joinWifi()) {
    fail(tr(STR_WIFI_CONN_FAILED));
    return false;
  }
  waitForWifi();
  return false;
}

bool MaatjeActivity::joinWifi() {
  WiFi.persistent(false);
  if (!(WiFi.getMode() & WIFI_MODE_STA) && !NetworkStartup::setMode(renderer, WIFI_STA)) return false;
  // Each try moves on to the next saved network (the first is the last one used).
  if (!NetworkStartup::beginSavedNetwork(wifiAttempt_++)) return false;
  ownsWifi_ = true;
  return true;
}

void MaatjeActivity::waitForWifi() {
  wifiDeadlineMs_ = millis() + kWifiConnectTimeoutMs;
  RenderLock lock(*this);
  phase_ = Phase::WifiConnecting;
  phaseStartedMs_ = millis();
  lock.unlock();
  requestUpdate();
}

void MaatjeActivity::openWifiPicker() {
  ownsWifi_ = true;  // the picker powers the radio and leaves it on for us
  const bool started = startActivityForResultWith<WifiSelectionActivity>(
      [this](const ActivityResult& result) {
        if (!result.isCancelled && WiFi.status() == WL_CONNECTED) {
          dispatch();
        } else {
          releaseWork();
          RenderLock lock(*this);
          phase_ = Phase::Idle;
          lock.unlock();
          teardownWifi();
          fail(tr(STR_WIFI_CONN_FAILED));
        }
      },
      true);
  if (!started) {
    releaseWork();
    fail(tr(STR_HERMES_ERR_MEMORY));
  }
}

void MaatjeActivity::pollWifi() {
  if (phase_ != Phase::WifiConnecting) return;
  if (WiFi.status() == WL_CONNECTED) {
    dispatch();
    return;
  }
  if (static_cast<int32_t>(millis() - wifiDeadlineMs_) >= 0) {
    if (!wifiRetried_) {
      // One more try with a fresh join: a busy router or a weak signal often
      // answers the second time.
      wifiRetried_ = true;
      LOG_INF("MAATJE", "Wi-Fi not joined yet (status %d), trying again", static_cast<int>(WiFi.status()));
      if (joinWifi()) {
        wifiDeadlineMs_ = millis() + kWifiConnectTimeoutMs;
        return;
      }
    }
    LOG_ERR("MAATJE", "Wi-Fi association timed out (status %d)", static_cast<int>(WiFi.status()));
    if (screen_ == Screen::Quiz && questions_.empty()) {
      // No internet after all: play a round from the device instead.
      releaseWork();
      {
        RenderLock lock(*this);
        phase_ = Phase::Idle;
      }
      if (SETTINGS.bluetoothEnabled) teardownWifi();
      if (startOfflineQuiz()) return;
    }
    const OfflineChat pendingJoke = offlineChat_;
    cancelWork();
    offlineChat_ = pendingJoke;  // fail() tells a built-in one instead
    fail(tr(STR_WIFI_CONN_FAILED));
  }
}

void MaatjeActivity::teardownWifi() {
  if (!ownsWifi_) return;
  WiFi.disconnect(false);
  delay(100);
  WiFi.mode(WIFI_OFF);
  esp_wifi_deinit();
  ownsWifi_ = false;
}

// ---------------------------------------------------------------------------
// Layout

Rect MaatjeActivity::headerRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, true);
  const int left = safe.x + metrics.contentSidePadding;
  const int width = std::max(0, safe.width - 2 * metrics.contentSidePadding);
  return Rect{left, safe.y + metrics.topPadding, width, metrics.headerHeight};
}

Rect MaatjeActivity::contentRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, true);
  const Rect header = headerRect();
  const int top = header.y + header.height + metrics.verticalSpacing;
  const int bottom = safe.y + safe.height - metrics.verticalSpacing;
  return Rect{header.x, top, header.width, std::max(0, bottom - top)};
}

std::vector<MaatjeActivity::Button> MaatjeActivity::layout() const {
  std::vector<Button> out;
  const Rect c = contentRect();
  const int bigButton = 58;

  // Problems with a quiz or story: Retry and Menu.
  if (phase_ == Phase::Idle && !error_.empty() && screen_ != Screen::Chat && screen_ != Screen::Home) {
    const int w = (c.width - kGap) / 2;
    const int y = c.y + c.height - bigButton;
    out.push_back(Button{Rect{c.x, y, w, bigButton}, Btn::Retry});
    out.push_back(Button{Rect{c.x + w + kGap, y, w, bigButton}, Btn::Menu});
    return out;
  }

  switch (screen_) {
    case Screen::Home: {
      const int topRow = 48;
      const int bottomRow = 44;
      out.push_back(Button{Rect{c.x, c.y + c.height - bottomRow, 150, bottomRow}, Btn::Sound});
      const Rect grid{c.x, c.y + topRow, c.width, c.height - topRow - bottomRow - kGap};
      const bool portrait = c.height > c.width;
      const int cols = portrait ? 2 : 3;
      const int rows = portrait ? 3 : 2;
      const int w = (grid.width - kGap * (cols - 1)) / cols;
      const int h = (grid.height - kGap * (rows - 1)) / rows;
      static constexpr Btn kTiles[] = {Btn::TileChat, Btn::TileGerman, Btn::TileFootball,
                                       Btn::TileMath, Btn::TileFacts,  Btn::TileStory};
      for (int i = 0; i < cols * rows; ++i) {
        const int col = i % cols;
        const int row = i / cols;
        out.push_back(Button{Rect{grid.x + col * (w + kGap), grid.y + row * (h + kGap), w, h}, kTiles[i]});
      }
      break;
    }
    case Screen::Chat: {
      static constexpr Btn kRow[] = {Btn::Talk, Btn::Type, Btn::Joke, Btn::Riddle};
      const int y = c.y + c.height - bigButton;
      if (phase_ != Phase::Idle) {
        // Only Stop/Cancel while busy, wide enough for "Annuleren".
        out.push_back(Button{Rect{c.x, y, (c.width - kGap) / 2, bigButton}, Btn::Talk});
      } else {
        // Each button as wide as its word plus an equal share of what's left,
        // so "Raadsel" fits next to "Typ".
        const int avail = c.width - kGap * 3;
        int widths[4];
        int sum = 0;
        for (int i = 0; i < 4; ++i) {
          widths[i] = renderer.getTextWidth(kButtonFont, buttonLabel(kRow[i]), EpdFontFamily::BOLD) + 28;
          sum += widths[i];
        }
        int x = c.x;
        for (int i = 0; i < 4; ++i) {
          int w = sum <= avail ? widths[i] + (avail - sum) / 4 : avail / 4;
          if (i == 3) w = c.x + c.width - x;  // the last one takes the rounding
          out.push_back(Button{Rect{x, y, w, bigButton}, kRow[i]});
          x += w + kGap;
        }
      }
      if (phase_ == Phase::Idle) {
        // Top row: the conversation list on the left, a new one on the right.
        const int lw = renderer.getTextWidth(kSmallFont, buttonLabel(Btn::Chats), EpdFontFamily::BOLD) + 36;
        out.push_back(Button{Rect{c.x, c.y, lw, kTopButtonHeight}, Btn::Chats});
        if (!chat_.empty()) {
          const int nw = renderer.getTextWidth(kSmallFont, buttonLabel(Btn::NewChat), EpdFontFamily::BOLD) + 36;
          out.push_back(Button{Rect{c.x + c.width - nw, c.y, nw, kTopButtonHeight}, Btn::NewChat});
        }
      }
      break;
    }
    case Screen::Chats: {
      out.push_back(Button{Rect{c.x, c.y, c.width, 54}, Btn::NewChat});
      constexpr int kRowH = 66;
      constexpr int kDelW = 64;
      const int top = c.y + 54 + kGap + 4;
      const int pager = 30;  // room for "1-6 van 9" under the rows
      const int fit = std::max(1, (c.y + c.height - pager - top + kGap) / (kRowH + kGap));
      const int rows = std::min(fit, kChatRows);
      const int count = static_cast<int>(chatIndex_.list.size());
      for (int i = 0; i < rows && chatsFirst_ + i < count; ++i) {
        const int y = top + i * (kRowH + kGap);
        out.push_back(Button{Rect{c.x, y, c.width - kDelW - kGap, kRowH},
                             static_cast<Btn>(static_cast<int>(Btn::Row0) + i)});
        out.push_back(Button{Rect{c.x + c.width - kDelW, y, kDelW, kRowH},
                             static_cast<Btn>(static_cast<int>(Btn::Del0) + i)});
      }
      // The list knows its page size even when empty (scrollChat uses it).
      if (count == 0) out.push_back(Button{Rect{c.x, top, 0, 0}, Btn::Row0});
      break;
    }
    case Screen::Quiz: {
      if (phase_ != Phase::Idle || questionIndex_ >= static_cast<int>(questions_.size())) break;
      const auto& q = questions_[static_cast<size_t>(questionIndex_)];
      const int n = static_cast<int>(q.choices.size());
      const int footer = bigButton + kGap;  // feedback row with the Next button
      const int h = n > 3 ? 48 : 54;
      int y = c.y + c.height - footer - n * h - (n - 1) * kGap;
      for (int i = 0; i < n; ++i) {
        out.push_back(Button{Rect{c.x, y, c.width, h}, static_cast<Btn>(static_cast<int>(Btn::Choice0) + i)});
        y += h + kGap;
      }
      if (answered_ >= 0) {
        out.push_back(Button{Rect{c.x, c.y + c.height - bigButton, c.width, bigButton}, Btn::Next});
      }
      break;
    }
    case Screen::QuizDone: {
      const int w = (c.width - kGap) / 2;
      const int y = c.y + c.height - bigButton;
      out.push_back(Button{Rect{c.x, y, w, bigButton}, Btn::Again});
      out.push_back(Button{Rect{c.x + w + kGap, y, w, bigButton}, Btn::Menu});
      break;
    }
    case Screen::StoryPick: {
      const int w = (c.width - kGap) / 2;
      const int top = c.y + 70;
      const int h = (c.y + c.height - top - kGap) / 2;
      for (int i = 0; i < 4; ++i) {
        out.push_back(Button{Rect{c.x + (i % 2) * (w + kGap), top + (i / 2) * (h + kGap), w, h},
                             static_cast<Btn>(static_cast<int>(Btn::Theme0) + i)});
      }
      break;
    }
    case Screen::Story: {
      if (phase_ != Phase::Idle || page_.text.empty()) break;
      if (page_.ended) {
        const int w = (c.width - kGap) / 2;
        const int y = c.y + c.height - bigButton;
        out.push_back(Button{Rect{c.x, y, w, bigButton}, Btn::Again});
        out.push_back(Button{Rect{c.x + w + kGap, y, w, bigButton}, Btn::Menu});
        break;
      }
      const int n = static_cast<int>(page_.choices.size());
      const int h = 50;
      int y = c.y + c.height - n * h - (n - 1) * kGap;
      for (int i = 0; i < n; ++i) {
        out.push_back(Button{Rect{c.x, y, c.width, h}, static_cast<Btn>(static_cast<int>(Btn::Choice0) + i)});
        y += h + kGap;
      }
      break;
    }
  }
  return out;
}

const char* MaatjeActivity::buttonLabel(const Btn id) const {
  switch (id) {
    case Btn::TileChat:
      return tr(STR_MAATJE_TALK_TILE);
    case Btn::TileGerman:
      return tr(STR_MAATJE_GERMAN);
    case Btn::TileFootball:
      return tr(STR_MAATJE_FOOTBALL);
    case Btn::TileMath:
      return tr(STR_MAATJE_MATH);
    case Btn::TileFacts:
      return tr(STR_MAATJE_FACTS);
    case Btn::TileStory:
      return tr(STR_MAATJE_STORY);
    case Btn::Talk:
      if (phase_ == Phase::Recording) return tr(STR_HERMES_STOP);
      if (phase_ != Phase::Idle) return tr(STR_CANCEL);
      return tr(STR_HERMES_TALK);
    case Btn::Type:
      return tr(STR_HERMES_TYPE);
    case Btn::Joke:
      return tr(STR_MAATJE_JOKE);
    case Btn::Riddle:
      return tr(STR_MAATJE_RIDDLE);
    case Btn::Next:
      return tr(STR_MAATJE_NEXT);
    case Btn::Again:
      return screen_ == Screen::QuizDone ? tr(STR_MAATJE_AGAIN) : tr(STR_MAATJE_NEW_STORY);
    case Btn::Menu:
      return launch_ == Launch::Pet ? tr(STR_PET_BACK) : tr(STR_MAATJE_MENU);
    case Btn::Retry:
      return tr(STR_MAATJE_RETRY);
    case Btn::Sound:
      return store_.sound ? tr(STR_MAATJE_SOUND_ON) : tr(STR_MAATJE_SOUND_OFF);
    case Btn::Chats:
      return tr(STR_MAATJE_CHATS);
    case Btn::NewChat:
      return screen_ == Screen::Chats ? tr(STR_MAATJE_NEW_CHAT_LONG) : tr(STR_MAATJE_NEW_CHAT);
    case Btn::Row0:
    case Btn::Row1:
    case Btn::Row2:
    case Btn::Row3:
    case Btn::Row4:
    case Btn::Row5: {
      const auto i = static_cast<size_t>(chatsFirst_ + static_cast<int>(id) - static_cast<int>(Btn::Row0));
      return i < chatIndex_.list.size() ? chatIndex_.list[i].title.c_str() : "";
    }
    case Btn::Del0:
    case Btn::Del1:
    case Btn::Del2:
    case Btn::Del3:
    case Btn::Del4:
    case Btn::Del5: {
      const auto i = static_cast<size_t>(chatsFirst_ + static_cast<int>(id) - static_cast<int>(Btn::Del0));
      return i < chatIndex_.list.size() && chatIndex_.list[i].id == deleteArmed_ ? tr(STR_MAATJE_DELETE_SURE) : "";
    }
    case Btn::Theme0:
    case Btn::Theme1:
    case Btn::Theme2:
    case Btn::Theme3:
      return I18N.get(kThemes[static_cast<int>(id) - static_cast<int>(Btn::Theme0)]);
    case Btn::Choice0:
    case Btn::Choice1:
    case Btn::Choice2:
    case Btn::Choice3: {
      const auto i = static_cast<size_t>(static_cast<int>(id) - static_cast<int>(Btn::Choice0));
      if (screen_ == Screen::Quiz && questionIndex_ < static_cast<int>(questions_.size())) {
        const auto& choices = questions_[static_cast<size_t>(questionIndex_)].choices;
        return i < choices.size() ? choices[i].c_str() : "";
      }
      return i < page_.choices.size() ? page_.choices[i].c_str() : "";
    }
  }
  return "";
}

// ---------------------------------------------------------------------------
// Drawing primitives

void MaatjeActivity::fillCircle(const int cx, const int cy, const int r, const bool black) const {
  constexpr int kPoints = 32;
  int xs[kPoints];
  int ys[kPoints];
  for (int i = 0; i < kPoints; ++i) {
    const float a = static_cast<float>(i) * 6.2831853f / kPoints;
    xs[i] = cx + static_cast<int>(std::lround(std::cos(a) * r));
    ys[i] = cy + static_cast<int>(std::lround(std::sin(a) * r));
  }
  renderer.fillPolygon(xs, ys, kPoints, black);
}

void MaatjeActivity::drawStar(const int cx, const int cy, const int r, const bool filled) const {
  int xs[10];
  int ys[10];
  for (int i = 0; i < 10; ++i) {
    const float a = -1.5707963f + static_cast<float>(i) * 3.1415926f / 5.0f;
    const float rr = (i % 2 == 0) ? static_cast<float>(r) : static_cast<float>(r) * 0.45f;
    xs[i] = cx + static_cast<int>(std::lround(std::cos(a) * rr));
    ys[i] = cy + static_cast<int>(std::lround(std::sin(a) * rr));
  }
  if (filled) {
    renderer.fillPolygon(xs, ys, 10, true);
  } else {
    for (int i = 0; i < 10; ++i) renderer.drawLine(xs[i], ys[i], xs[(i + 1) % 10], ys[(i + 1) % 10], 2, true);
  }
}

void MaatjeActivity::drawMascot(const int cx, const int cy, const int r, const bool happy) const {
#if MAATJE_PET
  if (petLook() && r >= 40) {
    // The pet itself (its small pose is about 104 px tall, close to 2r).
    const auto stage = static_cast<pet::Stage>(petStage);
    pet::art::drawCentered(renderer, pet::art::petSmall(stage, happy ? pet::art::Face::Happy : pet::art::Face::Sad),
                           cx, cy);
    return;
  }
#endif
  // A round buddy with a headband: black outline, white face.
  fillCircle(cx, cy, r, true);
  fillCircle(cx, cy, r - 4, false);
  renderer.fillRect(cx - r + 6, cy - r / 2 - 4, 2 * r - 12, std::max(4, r / 7), true);  // headband
  const int eyeY = cy - r / 6;
  const int eyeDx = r / 3;
  const int eyeR = std::max(3, r / 7);
  fillCircle(cx - eyeDx, eyeY, eyeR, true);
  fillCircle(cx + eyeDx, eyeY, eyeR, true);
  fillCircle(cx - eyeDx + eyeR / 3, eyeY - eyeR / 3, std::max(1, eyeR / 3), false);  // sparkle
  fillCircle(cx + eyeDx + eyeR / 3, eyeY - eyeR / 3, std::max(1, eyeR / 3), false);
  if (happy) {
    renderer.drawArc(r / 2, cx, cy + r / 6, -1, 1, 3, true);
    renderer.drawArc(r / 2, cx, cy + r / 6, 1, 1, 3, true);
  } else {
    fillCircle(cx, cy + r / 3, std::max(3, r / 6), true);  // "ooh" mouth while thinking
  }
}

void MaatjeActivity::drawTileIcon(const Btn id, const int cx, const int cy, const int size) const {
  const int r = size / 2;
  switch (id) {
    case Btn::TileChat: {
      renderer.fillRoundedRect(cx - r, cy - r * 3 / 4, 2 * r, r * 5 / 4, r / 3, Color::Black);
      const int xs[] = {cx - r / 2, cx - r / 6, cx - r / 2 - 4};
      const int ys[] = {cy + r / 2 - 2, cy + r / 2 - 2, cy + r};
      renderer.fillPolygon(xs, ys, 3, true);
      for (int i = -1; i <= 1; ++i) fillCircle(cx + i * r / 2, cy - r / 8, std::max(3, r / 9), false);
      break;
    }
    case Btn::TileGerman: {
      // The German flag in grayscale: black, dark grey, light grey.
      const int w = 2 * r;
      const int h = r * 4 / 3;
      const int x = cx - r;
      const int y = cy - h / 2;
      const int stripe = h / 3;
      renderer.fillRect(x, y, w, stripe, true);
      renderer.fillRectDither(x, y + stripe, w, stripe, Color::DarkGray);
      renderer.fillRectDither(x, y + 2 * stripe, w, h - 2 * stripe, Color::LightGray);
      renderer.drawRect(x, y, w, h, 2, true);
      break;
    }
    case Btn::TileFootball: {
      fillCircle(cx, cy, r, true);
      fillCircle(cx, cy, r - 3, false);
      int xs[5];
      int ys[5];
      const int pr = r * 2 / 5;
      for (int i = 0; i < 5; ++i) {
        const float a = -1.5707963f + static_cast<float>(i) * 1.2566371f;
        xs[i] = cx + static_cast<int>(std::lround(std::cos(a) * pr));
        ys[i] = cy + static_cast<int>(std::lround(std::sin(a) * pr));
        const int ox = cx + static_cast<int>(std::lround(std::cos(a) * (r - 2)));
        const int oy = cy + static_cast<int>(std::lround(std::sin(a) * (r - 2)));
        renderer.drawLine(xs[i], ys[i], ox, oy, 2, true);
      }
      renderer.fillPolygon(xs, ys, 5, true);
      break;
    }
    case Btn::TileMath: {
      const int t = std::max(4, r / 5);
      renderer.fillRect(cx - r, cy - t / 2 - r / 2, r, t, true);  // +
      renderer.fillRect(cx - r / 2 - t / 2, cy - r, t, r, true);
      renderer.fillRect(cx + r / 6, cy + r / 3, r * 5 / 6, t, true);  // =
      renderer.fillRect(cx + r / 6, cy + r / 3 + 2 * t, r * 5 / 6, t, true);
      renderer.drawLine(cx + r / 6, cy - r, cx + r, cy - r / 6, t, true);  // x
      renderer.drawLine(cx + r, cy - r, cx + r / 6, cy - r / 6, t, true);
      renderer.drawLine(cx - r, cy + r / 2, cx - r / 4, cy + r / 2, t, true);  // -
      break;
    }
    case Btn::TileFacts: {
      // Light bulb.
      fillCircle(cx, cy - r / 4, r * 3 / 4, true);
      fillCircle(cx, cy - r / 4, r * 3 / 4 - 4, false);
      renderer.fillRect(cx - r / 3, cy + r / 2, r * 2 / 3, r / 2, true);
      renderer.drawLine(cx - r / 3, cy + r * 2 / 3, cx + r / 3, cy + r * 2 / 3, 2, false);
      renderer.drawLine(cx - r / 6, cy, cx, cy - r / 3, 2, true);
      renderer.drawLine(cx, cy - r / 3, cx + r / 6, cy, 2, true);
      break;
    }
    case Btn::TileStory: {
      // An open book.
      const int w = r;
      const int h = r * 3 / 2;
      renderer.drawRect(cx - w, cy - h / 2, w, h, 3, true);
      renderer.drawRect(cx, cy - h / 2, w, h, 3, true);
      for (int i = 1; i <= 3; ++i) {
        const int y = cy - h / 2 + i * h / 4;
        renderer.drawLine(cx - w + 8, y, cx - 8, y, 2, true);
        renderer.drawLine(cx + 8, y, cx + w - 8, y, 2, true);
      }
      break;
    }
    default:
      break;
  }
}

int MaatjeActivity::drawWrapped(const int font, const Rect& rect, const std::string& text, const bool centered,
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

void MaatjeActivity::drawButton(const Button& button) const {
  const Rect& r = button.rect;
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int radius = std::max(8, metrics.optionPopupSelectionRadius);
  const bool isTile = button.id <= Btn::TileStory;
  bool inverted = false;
  bool marked = false;  // the right answer after answering
  if (screen_ == Screen::Quiz && button.id >= Btn::Choice0 && button.id <= Btn::Choice3 && answered_ >= 0 &&
      questionIndex_ < static_cast<int>(questions_.size())) {
    const int i = static_cast<int>(button.id) - static_cast<int>(Btn::Choice0);
    const int right = questions_[static_cast<size_t>(questionIndex_)].answer;
    inverted = i == right;
    marked = i == answered_ && i != right;  // the wrong pick gets a cross
  }
  const bool deleteButton = button.id >= Btn::Del0 && button.id <= Btn::Del5;
  if (button.id == Btn::Next || (button.id == Btn::Talk && phase_ != Phase::Idle) ||
      (deleteButton && *buttonLabel(button.id) != '\0')) {
    inverted = true;
  }

  if (inverted) {
    renderer.fillRoundedRect(r.x, r.y, r.width, r.height, radius, Color::Black);
  } else {
    renderer.fillRoundedRect(r.x, r.y, r.width, r.height, radius, Color::White);
    renderer.drawRoundedRect(r.x, r.y, r.width, r.height, isTile ? 3 : 2, radius, true);
  }

  const char* label = buttonLabel(button.id);
  if (deleteButton && !inverted) {
    // A bin-like cross; tapping it once turns the button into "Wis?".
    const int s = 9;
    const int cx = r.x + r.width / 2;
    const int cy = r.y + r.height / 2;
    renderer.drawLine(cx - s, cy - s, cx + s, cy + s, 3, true);
    renderer.drawLine(cx + s, cy - s, cx - s, cy + s, 3, true);
    return;
  }
  if (isTile) {
    const int lh = renderer.getLineHeight(kButtonFont);
    const int iconSize = std::min(r.width / 2, r.height - lh - 30);
    const int cy = r.y + 12 + iconSize / 2;
    drawTileIcon(button.id, r.x + r.width / 2, cy, iconSize);
    const int w = renderer.getTextWidth(kButtonFont, label, EpdFontFamily::BOLD);
    renderer.drawText(kButtonFont, r.x + (r.width - w) / 2, r.y + r.height - lh - 10, label, true,
                      EpdFontFamily::BOLD);
    return;
  }
  // One word that doesn't fit ("Raadsel" on a quarter-width button) drops to
  // the small font rather than being cut off.
  int font = button.id == Btn::Sound || button.id == Btn::Chats || deleteButton ||
                     (button.id == Btn::NewChat && screen_ == Screen::Chat)
                 ? kSmallFont
                 : kButtonFont;
  if (std::string(label).find(' ') == std::string::npos) {
    for (const int smaller : {kSmallFont, kLabelFont}) {
      if (renderer.getTextWidth(font, label, EpdFontFamily::BOLD) <= r.width - 16) break;
      font = smaller;
    }
  }
  const auto lines = renderer.wrappedText(font, label, r.width - 16, 2, EpdFontFamily::BOLD);
  const int lh = renderer.getLineHeight(font);
  int y = r.y + (r.height - lh * static_cast<int>(lines.size())) / 2;
  for (const std::string& line : lines) {
    const int w = renderer.getTextWidth(font, line.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(font, r.x + (r.width - w) / 2, y, line.c_str(), !inverted, EpdFontFamily::BOLD);
    y += lh;
  }
  if (marked) {
    const int s = r.height / 4;
    const int x = r.x + 18 + s;
    const int cy = r.y + r.height / 2;
    renderer.drawLine(x - s, cy - s, x + s, cy + s, 4, true);
    renderer.drawLine(x + s, cy - s, x - s, cy + s, 4, true);
  }
  if (inverted && screen_ == Screen::Quiz && button.id != Btn::Next) {
    // Tick on the right answer.
    const int s = r.height / 4;
    const int x = r.x + 18;
    const int cy = r.y + r.height / 2;
    renderer.drawLine(x, cy, x + s, cy + s, 4, false);
    renderer.drawLine(x + s, cy + s, x + 2 * s + s / 2, cy - s, 4, false);
  }
}

// ---------------------------------------------------------------------------
// Screens

void MaatjeActivity::drawBusy(const Rect& area) const {
#if MAATJE_PET
  if (petLook()) {
    drawPetBusy(area);
    return;
  }
#endif
  const int r = std::min(60, area.height / 4);
  const int cy = area.y + area.height / 2 - r / 2;
  drawMascot(area.x + area.width / 2, cy, r, phase_ == Phase::Recording);
  char buffer[128];
  const auto elapsed = static_cast<unsigned>((millis() - phaseStartedMs_) / 1000);
  const char* text = tr(STR_MAATJE_THINKING);
  if (phase_ == Phase::Recording) {
    snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_LISTENING), elapsed);
    text = buffer;
  } else if (phase_ == Phase::WifiConnecting) {
    text = tr(STR_HERMES_STATUS_WIFI);
  } else if (elapsed >= 3) {
    snprintf(buffer, sizeof(buffer), "%s %us", tr(STR_MAATJE_THINKING), elapsed);
    text = buffer;
  }
  drawWrapped(kBigFont, Rect{area.x, cy + r + 16, area.width, area.height - (cy + r + 16 - area.y)}, text, true, 3,
              EpdFontFamily::BOLD);
}

#if MAATJE_PET
// The pet thinking (with a thought cloud), listening or waiting for Wi-Fi:
// the big pose from the room, centred with its line of text underneath.
void MaatjeActivity::drawPetBusy(const Rect& area) const {
  using pet::art::Face;
  const auto stage = static_cast<pet::Stage>(petStage);
  const bool thinking = phase_ == Phase::Thinking;
  const auto& body = pet::art::pet(stage, phase_ == Phase::Recording ? Face::Excited : Face::Happy);
  const auto elapsed = static_cast<unsigned>((millis() - phaseStartedMs_) / 1000);

  char buffer[128];
  if (phase_ == Phase::Recording) {
    snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_LISTENING), elapsed);
  } else if (phase_ == Phase::WifiConnecting) {
    snprintf(buffer, sizeof(buffer), "%s", tr(STR_HERMES_STATUS_WIFI));
  } else {
    snprintf(buffer, sizeof(buffer), tr(STR_PET_THINKING), speakerName());
  }
  const int textWidth = area.width - 24;
  const auto lines = renderer.wrappedText(kBigFont, buffer, textWidth, 2, EpdFontFamily::BOLD);
  const int lh = renderer.getLineHeight(kBigFont);
  const int textH = lh * static_cast<int>(lines.size());
  const int smallH = renderer.getLineHeight(kSmallFont);

  // Thought cloud: above the head, to the right, kept clear of the pet.
  const int cloudRx = 50;
  const int cloudRy = 30;
  const int cloudSpace = thinking ? cloudRy * 2 + 22 : 0;  // room reserved above the pet
  const int gap = 20;
  const int total = cloudSpace + body.height + gap + textH + (thinking ? smallH + 6 : 0);
  const int cx = area.x + area.width / 2;
  const int top = area.y + std::max(0, (area.height - total) / 2) + cloudSpace;
  pet::art::draw(renderer, body, cx - body.width / 2, top);

  if (thinking) {
    const int cloudX = std::min(cx + body.width / 2, area.x + area.width - cloudRx - 4);
    const int cloudY = top - 22 - cloudRy;
    // Two puffs from the head up to the cloud, both above the pet.
    pet::art::ring(renderer, cloudX - cloudRx + 2, top - 8, 6, 5, 3);
    pet::art::ring(renderer, cloudX - cloudRx + 16, top - 18, 8, 7, 3);
    pet::art::ring(renderer, cloudX, cloudY, cloudRx, cloudRy, 3);
    // Dots fill in one by one with each 3 s refresh.
    const int lit = static_cast<int>(elapsed / 3 % 3) + 1;
    for (int i = 0; i < 3; ++i) {
      const int dx = (i - 1) * 26;
      if (i < lit) {
        pet::art::fillEllipse(renderer, cloudX + dx, cloudY, 7, 7, Color::Black);
      } else {
        pet::art::ring(renderer, cloudX + dx, cloudY, 7, 7, 2);
      }
    }
  }

  int y = top + body.height + gap;
  for (const std::string& line : lines) {
    const int w = renderer.getTextWidth(kBigFont, line.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(kBigFont, area.x + (area.width - w) / 2, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += lh;
  }
  if (thinking && elapsed >= 3) {
    snprintf(buffer, sizeof(buffer), "%u s", elapsed);
    const int w = renderer.getTextWidth(kSmallFont, buffer);
    renderer.drawText(kSmallFont, area.x + (area.width - w) / 2, y + 6, buffer);
  }
}
#endif

void MaatjeActivity::drawHome(const std::vector<Button>& buttons) const {
  const Rect c = contentRect();
  char buffer[128];
  if (!celebrate_.empty()) {
    snprintf(buffer, sizeof(buffer), "%s", celebrate_.c_str());
  } else if (!store_.name.empty()) {
    snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_HELLO_NAME), store_.name.c_str());
  } else {
    snprintf(buffer, sizeof(buffer), "%s", tr(STR_MAATJE_HELLO));
  }
  drawMascot(c.x + 18, c.y + 18, 18, true);
  const int greetWidth = c.width - 46;
  const int greetFont =
      renderer.getTextWidth(kBigFont, buffer, EpdFontFamily::BOLD) <= greetWidth ? kBigFont : kBodyFont;
  drawWrapped(greetFont, Rect{c.x + 46, c.y + 2, greetWidth, 44}, buffer, false, 1, EpdFontFamily::BOLD);
  for (const Button& button : buttons) drawButton(button);
  const char* hint = APPLAB_STORE.hasKey() ? tr(STR_MAATJE_HOLD_HINT) : tr(STR_MAATJE_ERR_NO_KEY);
  const int hintX = c.x + 150 + kGap;
  const int lh = renderer.getLineHeight(kSmallFont);
  const auto lines = renderer.wrappedText(kSmallFont, hint, c.x + c.width - hintX, 2);
  int hy = c.y + c.height - 22 - lh * static_cast<int>(lines.size()) / 2;
  for (const std::string& line : lines) {
    renderer.drawText(kSmallFont, hintX, hy, line.c_str());
    hy += lh;
  }
}

void MaatjeActivity::drawChat(const Rect& area) {
  if (phase_ != Phase::Idle) {
    drawBusy(area);
    return;
  }
  if (chat_.empty()) {
    drawMascot(area.x + area.width / 2, area.y + area.height / 3, 50, true);
    drawWrapped(kBigFont, Rect{area.x + 20, area.y + area.height / 3 + 70, area.width - 40, area.height / 2},
                tr(STR_MAATJE_CHAT_EMPTY), true, 4);
    return;
  }

  // Speech bubbles, like a messaging app: the pet on the left in an outlined
  // bubble under its name, the child on the right in a black one.
  constexpr int kPadX = 12;
  constexpr int kPadY = 8;
  constexpr int kRadius = 14;
  constexpr int kBubbleGap = 10;
  constexpr int kScrollBar = 10;  // kept free on the right for the scroll bar
  const int lh = renderer.getLineHeight(kChatFont);
  const int nameH = renderer.getLineHeight(kLabelFont) + 4;
  const int width = area.width - kScrollBar;
  const int maxText = width * 82 / 100 - 2 * kPadX;

  struct Bubble {
    bool child;
    bool named;  // the pet's name sits above it
    std::vector<std::string> lines;  // "" = a paragraph break
    int textWidth;
    int top;  // from the top of the whole conversation
    int height;
  };
  std::vector<Bubble> bubbles;
  bubbles.reserve(chat_.size());
  int total = 0;
  for (size_t i = 0; i < chat_.size(); ++i) {
    const ChatLine& line = chat_[i];
    Bubble b{line.fromChild, !line.fromChild && (i == 0 || chat_[i - 1].fromChild), {}, 0, 0, 0};
    // Paragraph by paragraph, so line breaks (a riddle's answer) survive.
    size_t pos = 0;
    while (pos <= line.text.size()) {
      size_t nl = line.text.find('\n', pos);
      if (nl == std::string::npos) nl = line.text.size();
      const std::string paragraph = line.text.substr(pos, nl - pos);
      if (paragraph.find_first_not_of(" \r\t") == std::string::npos) {
        if (!b.lines.empty() && !b.lines.back().empty()) b.lines.emplace_back();
      } else {
        for (std::string& wrapped : renderer.wrappedText(kChatFont, paragraph.c_str(), maxText, 40)) {
          b.textWidth = std::max(b.textWidth, renderer.getTextWidth(kChatFont, wrapped.c_str()));
          b.lines.push_back(std::move(wrapped));
        }
      }
      if (nl >= line.text.size()) break;
      pos = nl + 1;
    }
    while (!b.lines.empty() && b.lines.back().empty()) b.lines.pop_back();
    if (b.lines.empty()) continue;
    int textH = 0;
    for (const std::string& l : b.lines) textH += l.empty() ? lh / 2 : lh;
    if (!bubbles.empty()) total += kBubbleGap + (bubbles.back().child != b.child ? 4 : 0);
    if (b.named) total += nameH;
    b.top = total;
    b.height = textH + 2 * kPadY;
    total += b.height;
    bubbles.push_back(std::move(b));
  }

  chatPage_ = std::max(lh, area.height - 2 * lh);
  chatScroll_ = std::min(chatScroll_, std::max(0, total - area.height));
  // Bottom of the conversation sits at the bottom of the area, scrolled up by chatScroll_.
  const int origin = area.y + area.height + chatScroll_ - total;
  const GfxRenderer::ClipScope clip(renderer, area.x, area.y, area.width, area.height);
  for (const Bubble& b : bubbles) {
    const int y = origin + b.top;
    if (y > area.y + area.height || y + b.height < area.y - nameH) continue;
    const int w = std::max(b.textWidth + 2 * kPadX, 2 * kRadius + 8);
    const int x = b.child ? area.x + width - w : area.x;
    if (b.named) renderer.drawText(kLabelFont, x + 4, y - nameH, speakerName(), true, EpdFontFamily::BOLD);
    if (b.child) {
      // The corner nearest the speaker stays square, like a speech-bubble tail.
      renderer.fillRoundedRect(x, y, w, b.height, kRadius, true, true, true, false, Color::Black);
    } else {
      renderer.fillRoundedRect(x, y, w, b.height, kRadius, Color::White);
      renderer.drawRoundedRect(x, y, w, b.height, 2, kRadius, true);
    }
    int ty = y + kPadY;
    for (const std::string& l : b.lines) {
      if (l.empty()) {
        ty += lh / 2;
        continue;
      }
      renderer.drawText(kChatFont, x + kPadX, ty, l.c_str(), !b.child);
      ty += lh;
    }
  }
  if (total > area.height) {
    GUI.drawSideScrollBar(renderer, area, total, std::max(0, total - area.height - chatScroll_), area.height);
  }
}

void MaatjeActivity::drawChatList(const std::vector<Button>& buttons) const {
  const Rect c = contentRect();
  const int count = static_cast<int>(chatIndex_.list.size());
  int lastBottom = c.y + 54;
  for (const Button& button : buttons) {
    if (button.id == Btn::NewChat || (button.id >= Btn::Del0 && button.id <= Btn::Del5)) {
      drawButton(button);
      continue;
    }
    if (button.id < Btn::Row0 || button.id > Btn::Row5 || button.rect.width == 0) continue;
    const auto i = static_cast<size_t>(chatsFirst_ + static_cast<int>(button.id) - static_cast<int>(Btn::Row0));
    if (i >= chatIndex_.list.size()) continue;
    const auto& summary = chatIndex_.list[i];
    const Rect& r = button.rect;
    const bool open = summary.id == chatIndex_.current;
    renderer.fillRoundedRect(r.x, r.y, r.width, r.height, 12, Color::White);
    renderer.drawRoundedRect(r.x, r.y, r.width, r.height, open ? 3 : 1, 12, true);
    if (open) renderer.fillRect(r.x + 6, r.y + 10, 6, r.height - 20, true);  // marks the open conversation
    const int tx = r.x + 22;
    const int tw = r.width - 22 - 12;
    const std::string title =
        renderer.truncatedText(kBodyFont, summary.title.empty() ? "..." : summary.title.c_str(), tw, EpdFontFamily::BOLD);
    // Title and the line under it, centred together in the row.
    const int titleH = renderer.getLineHeight(kBodyFont);
    const int subH = renderer.getLineHeight(kSmallFont);
    const int ty = r.y + (r.height - titleH - subH - 2) / 2;
    renderer.drawText(kBodyFont, tx, ty, title.c_str(), true, EpdFontFamily::BOLD);
    char sub[64];
    snprintf(sub, sizeof(sub), tr(STR_MAATJE_CHAT_COUNT), static_cast<int>(summary.count));
    std::string line = sub;
    if (open) {
      line += " - ";
      line += tr(STR_MAATJE_CHAT_OPEN);
    }
    renderer.drawText(kSmallFont, tx, ty + titleH + 2, line.c_str());
    lastBottom = r.y + r.height;
  }
  if (count == 0) {
    drawWrapped(kBodyFont, Rect{c.x + 20, c.y + 120, c.width - 40, 120}, tr(STR_MAATJE_CHATS_EMPTY), true, 3);
    return;
  }
  const int rows = chatListRows();
  if (count > rows) {
    char pager[48];
    snprintf(pager, sizeof(pager), tr(STR_MAATJE_CHATS_PAGE), chatsFirst_ + 1, std::min(count, chatsFirst_ + rows),
             count);
    drawWrapped(kSmallFont, Rect{c.x, lastBottom + 8, c.width, 24}, pager, true, 1);
  }
}

void MaatjeActivity::drawQuiz(const Rect& area) const {
  if (phase_ != Phase::Idle || questions_.empty()) {
    drawBusy(area);
    return;
  }
  const auto& q = questions_[static_cast<size_t>(questionIndex_)];
  char buffer[64];
  snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_QUESTION_N), questionIndex_ + 1,
           static_cast<int>(questions_.size()));
  renderer.drawText(kSmallFont, area.x, area.y, buffer, true, EpdFontFamily::BOLD);
  for (int i = 0; i < roundStars_ && i < 8; ++i) {
    drawStar(area.x + area.width - 14 - i * 30, area.y + 12, 12, true);
  }
  const int firstChoiceY = [&] {
    int top = area.y + area.height;
    for (const Button& b : layout()) {
      if (b.id >= Btn::Choice0 && b.id <= Btn::Choice3) top = std::min(top, b.rect.y);
    }
    return top;
  }();
  const int qTop = area.y + renderer.getLineHeight(kSmallFont) + 8;
  const int used = drawWrapped(kBigFont, Rect{area.x, qTop, area.width, firstChoiceY - qTop - 6}, q.question, true,
                               4, EpdFontFamily::BOLD);
  if (answered_ >= 0) {
    // Feedback in the space between the question and the answers.
    const bool right = answered_ == q.answer;
    const int top = qTop + used + 14;
    const Rect box{area.x, top, area.width, std::max(0, firstChoiceY - top - 10)};
    const int head = drawWrapped(kBigFont, box, right ? tr(STR_MAATJE_RIGHT) : tr(STR_MAATJE_WRONG), true, 1,
                                 EpdFontFamily::BOLD);
    if (!q.fact.empty()) {
      drawWrapped(kBodyFont, Rect{box.x, box.y + head + 4, box.width, std::max(0, box.height - head - 4)}, q.fact,
                  true, 6);
    }
  }
}

void MaatjeActivity::drawQuizDone(const Rect& area) const {
  const int total = static_cast<int>(questions_.size());
  const bool great = correct_ * 5 >= total * 4;
  drawMascot(area.x + area.width / 2, area.y + 60, 50, true);
  char buffer[96];
  snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_SCORE), correct_, total);
  const int scoreY = area.y + 140;
  // Score in large digits.
  const int w = renderer.getTextWidth(kBigFont, buffer, EpdFontFamily::BOLD) * 2;
  int x = area.x + (area.width - w) / 2;
  for (const char* p = buffer; *p; ++p) {
    x += renderer.drawScaledCodepoint(kBigFont, static_cast<uint8_t>(*p), EpdFontFamily::BOLD, x, scoreY + 40, 512);
  }
  const char* cheer = correct_ == total ? tr(STR_MAATJE_PERFECT) : great ? tr(STR_MAATJE_GREAT) : tr(STR_MAATJE_GOOD_TRY);
  drawWrapped(kBigFont, Rect{area.x, scoreY + 70, area.width, 80}, cheer, true, 2, EpdFontFamily::BOLD);
  snprintf(buffer, sizeof(buffer), tr(STR_MAATJE_STARS_EARNED), roundStars_);
  drawWrapped(kBodyFont, Rect{area.x, scoreY + 160, area.width, 40}, buffer, true, 1);
  for (int i = 0; i < roundStars_ && i < 7; ++i) {
    const int n = std::min(roundStars_, 7);
    drawStar(area.x + area.width / 2 + (i * 2 - (n - 1)) * 22, scoreY + 230, 18, true);
  }
}

void MaatjeActivity::drawStory(const Rect& area) const {
  if (phase_ != Phase::Idle || page_.text.empty()) {
    drawBusy(area);
    return;
  }
  int top = area.y + area.height;
  for (const Button& b : layout()) top = std::min(top, b.rect.y);
  std::string text = page_.text;
  if (page_.ended) {
    text += "\n";
    text += tr(STR_MAATJE_THE_END);
  }
  // Paragraphs one by one so line breaks survive wrapping.
  int y = area.y;
  size_t pos = 0;
  while (pos <= text.size() && y < top) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    const std::string paragraph = text.substr(pos, end - pos);
    if (!paragraph.empty()) {
      y += drawWrapped(kBodyFont, Rect{area.x, y, area.width, top - y - 6}, paragraph, false, 20,
                       page_.ended && pos > 0 && end == text.size() ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    }
    if (end >= text.size()) break;
    pos = end + 1;
  }
}

void MaatjeActivity::render(RenderLock&&) {
  // A pet visit never shows Maatje's home: loop() is about to return to the pet.
  if (launch_ == Launch::Pet && screen_ == Screen::Home && phase_ == Phase::Idle) return;
  renderer.clearScreen();
  const Rect header = headerRect();
  const Rect content = contentRect();
  const auto buttons = layout();

  // Header: the screen's title and the star count.
  char subtitle[96];
  snprintf(subtitle, sizeof(subtitle), tr(STR_MAATJE_STARS_RANK), static_cast<unsigned>(store_.stars),
           I18N.get(rankName(store_.rank())));
  const char* title = speakerName();
  if (screen_ == Screen::Quiz || screen_ == Screen::QuizDone) title = I18N.get(topicName(topic_));
  if (screen_ == Screen::Story || screen_ == Screen::StoryPick) title = tr(STR_MAATJE_STORY);
  if (screen_ == Screen::Chats) title = tr(STR_MAATJE_CHATS);
  GUI.drawHeader(renderer, header, title, subtitle);

  if (phase_ == Phase::Idle && !error_.empty() && screen_ != Screen::Chat && screen_ != Screen::Home) {
    drawMascot(content.x + content.width / 2, content.y + 70, 50, false);
    drawWrapped(kBigFont, Rect{content.x + 20, content.y + 140, content.width - 40, content.height - 220}, error_,
                true, 4);
    for (const Button& button : buttons) drawButton(button);
  } else {
    switch (screen_) {
      case Screen::Home:
        drawHome(buttons);
        break;
      case Screen::Chat: {
        int top = content.y + content.height;
        int chatY = content.y;
        for (const Button& b : buttons) {
          if (b.id == Btn::Chats || b.id == Btn::NewChat) {
            chatY = std::max(chatY, b.rect.y + b.rect.height + kGap);
          } else {
            top = std::min(top, b.rect.y);
          }
        }
        drawChat(Rect{content.x, chatY, content.width, std::max(0, top - kGap - chatY)});
        for (const Button& button : buttons) drawButton(button);
        break;
      }
      case Screen::Chats:
        drawChatList(buttons);
        break;
      case Screen::Quiz:
        drawQuiz(content);
        for (const Button& button : buttons) drawButton(button);
        break;
      case Screen::QuizDone:
        drawQuizDone(content);
        for (const Button& button : buttons) drawButton(button);
        break;
      case Screen::StoryPick:
        drawWrapped(kBigFont, Rect{content.x, content.y + 10, content.width, 50}, tr(STR_MAATJE_PICK_THEME), true,
                    1, EpdFontFamily::BOLD);
        for (const Button& button : buttons) drawButton(button);
        break;
      case Screen::Story:
        drawStory(content);
        for (const Button& button : buttons) drawButton(button);
        break;
    }
  }

  GUI.drawButtonHints(renderer, tr(STR_BACK), screen_ == Screen::Chat ? tr(STR_HERMES_TYPE) : "", tr(STR_DIR_UP),
                      tr(STR_DIR_DOWN));
  // A full-ish refresh when the screen changes keeps e-ink ghosting away.
  static Screen lastScreen = Screen::Home;
  renderer.displayBuffer(lastScreen != screen_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  lastScreen = screen_;
}
