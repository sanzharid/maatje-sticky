#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MaatjeChats.h"
#include "MaatjeProtocol.h"
#include "MaatjeStore.h"
#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"

namespace applab {
struct GeminiJob;
}
namespace hermes {
struct RecordJob;
}

// Maatje: a friendly assistant for a young child, on Gemini.
//
// Home is a grid of big tiles: Talk (voice or typed chat), German, Football and
// Fun-facts quizzes (questions written by Gemini at an adaptive level), Maths
// (sums made on the device, works offline) and Story (a choose-your-own
// adventure with the child as the hero). Right answers and finished stories
// earn stars, which climb through football ranks. The parent describes the
// child in /.crosspoint/maatje/profiel.txt; the Gemini key is App Lab's.
//
// Voice goes straight to Gemini as a WAV clip (no separate speech-to-text).
// Hold the AI button to talk when Settings > AI button: hold is "Maatje".
class MaatjeActivity final : public Activity {
 public:
  static constexpr const char* kName = "Maatje";
  // Pet: opened by the pet firmware for one thing (`Start`); leaving that
  // screen returns to the pet instead of showing Maatje's home.
  enum class Launch : uint8_t { AppsMenu, PushToTalk, Pet };
  enum class Start : uint8_t { Home, Chat, Talk, Joke, Riddle, German, Football, Math, Facts, Story };

  // What happened during a pet visit, taken (and reset) by the pet afterwards.
  struct PetStats {
    int stars = 0;
    int chats = 0;
    int rounds = 0;
    int stories = 0;
  };

  explicit MaatjeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                          const Launch launch = Launch::AppsMenu, const Start start = Start::Home)
      : Activity(kName, renderer, mappedInput), launch_(launch), start_(start) {}

  // Starts recording until the AI (power) button is released.
  void beginPushToTalk();

  // Pet firmware: who Maatje plays (name, stage, mood), sent with every request.
  static void setPetRole(const std::string& role);
  // Pet firmware: how the pet looks (pet::Stage) and its name, so Maatje's
  // screens show the dragon instead of the round mascot.
  static void setPetLook(int stage, const std::string& name);
  static PetStats takePetStats();

  // Serial test hooks (CMD:MAATJE...): a tap at logical coordinates and a typed
  // chat line, consumed on the next loop().
  static void injectTap(int x, int y);
  static void injectText(const std::string& text);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return phase_ != Phase::Idle; }

 private:
  enum class Screen : uint8_t { Home, Chat, Chats, Quiz, QuizDone, StoryPick, Story };
  enum class Phase : uint8_t { Idle, WifiConnecting, Thinking, Recording };
  enum class Request : uint8_t { None, Chat, Quiz, Story };

  // Every tappable thing on screen; layout() returns them for both drawing and
  // hit-testing, so the two never disagree.
  enum class Btn : uint8_t {
    TileChat,
    TileGerman,
    TileFootball,
    TileMath,
    TileFacts,
    TileStory,
    Talk,
    Type,
    Joke,
    Riddle,
    Choice0,
    Choice1,
    Choice2,
    Choice3,
    Next,
    Again,
    Menu,
    Retry,
    Theme0,
    Theme1,
    Theme2,
    Theme3,
    Sound,
    Chats,    // the chat's "Gesprekken" button: the list of conversations
    NewChat,  // a fresh conversation
    Row0,     // conversations in the list (kChatRows of them)
    Row1,
    Row2,
    Row3,
    Row4,
    Row5,
    Del0,     // their delete buttons
    Del1,
    Del2,
    Del3,
    Del4,
    Del5,
  };
  static constexpr int kChatRows = 6;
  struct Button {
    Rect rect;
    Btn id;
  };
  struct ChatLine {
    bool fromChild;
    std::string text;
  };

  // --- state (mutated under RenderLock, read by render()) ---
  const Launch launch_;
  const Start start_;
  uint32_t deleteArmed_ = 0;  // conversation whose delete was tapped once (the next tap deletes it)
  bool finishing_ = false;
  MaatjeStore store_;
  Screen screen_ = Screen::Home;
  Phase phase_ = Phase::Idle;
  uint32_t phaseStartedMs_ = 0;
  uint32_t lastTickMs_ = 0;
  std::string error_;
  std::string celebrate_;  // "New rank!" banner on Home, cleared on the next tap

  // Chat
  std::vector<ChatLine> chat_;  // the open conversation
  int chatScroll_ = 0;          // pixels scrolled up from the newest
  int chatPage_ = 1;            // pixels one page scrolls, from the last render
  maatje::chats::Index chatIndex_;
  int chatsFirst_ = 0;  // first conversation shown in the list
  bool pushToTalk_ = false;

  // Quiz
  maatje::QuizTopic topic_ = maatje::QuizTopic::German;
  std::vector<maatje::QuizQuestion> questions_;
  int questionIndex_ = 0;
  int answered_ = -1;  // chosen index for the current question, -1 = not yet
  int correct_ = 0;
  int roundStars_ = 0;

  // Story
  std::vector<maatje::Turn> storyTurns_;
  maatje::StoryPage page_;
  int storyPages_ = 0;

  // --- work in flight ---
  applab::GeminiJob* job_ = nullptr;
  hermes::RecordJob* rec_ = nullptr;
  bool discardRecording_ = false;
  Request request_ = Request::None;  // what job_ / pendingBody_ is for
  std::string pendingBody_;          // waiting for Wi-Fi
  std::string lastBody_;             // for Retry
  Request lastRequest_ = Request::None;
  bool ownsWifi_ = false;
  uint32_t wifiDeadlineMs_ = 0;
  bool wifiRetried_ = false;
  // A joke or riddle asked online: if the request fails, tell a built-in one.
  enum class OfflineChat : uint8_t { None, Joke, Riddle };
  OfflineChat offlineChat_ = OfflineChat::None;
  uint8_t wifiAttempt_ = 0;

  // Input
  void handleButtons();
  void handleTouch();
  void handleInjected();
  void tap(int x, int y);
  void press(Btn id);
  void scrollChat(int lines);

  // Flows
  void goHome();
  void openChat();
  void openKeyboard();
  void sendChatText(const std::string& shown, const std::string& prompt);
  void toggleRecording();
  void finishRecording();
  void startQuiz(maatje::QuizTopic topic);
  void showQuestion(int index);
  void answer(int choice);
  void nextQuestion();
  void startStory(int theme);
  void chooseStory(int choice);
  void addStars(int stars);

  // Requests
  void send(Request kind, std::string body);
  void dispatch();
  void pollJob();
  void onReply(Request kind, const std::string& text);
  void fail(const std::string& message);
  // Offline play (MaatjeOffline): a quiz round without Gemini, a built-in joke.
  bool online() const;
  bool startOfflineQuiz();
  void cacheQuizRound(const std::vector<maatje::QuizQuestion>& round);
  void tellOffline(OfflineChat kind);
  void cancelWork();
  void releaseWork();

  // Wi-Fi
  bool ensureWifi();
  bool joinWifi();
  void waitForWifi();
  void openWifiPicker();
  void pollWifi();
  void teardownWifi();

  // Layout and drawing
  std::vector<Button> layout() const;
  Rect contentRect() const;
  Rect headerRect() const;
  const char* buttonLabel(Btn id) const;
  void drawHome(const std::vector<Button>& buttons) const;
  void drawChat(const Rect& area);
  void drawQuiz(const Rect& area) const;
  void drawQuizDone(const Rect& area) const;
  void drawStory(const Rect& area) const;
  void drawBusy(const Rect& area) const;
  void drawButton(const Button& button) const;
  void drawTileIcon(Btn id, int cx, int cy, int size) const;
  void drawMascot(int cx, int cy, int r, bool happy) const;
  bool petLook() const;
  void drawPetBusy(const Rect& area) const;
  const char* speakerName() const;
  // Conversations (MaatjeChats)
  void loadChats();
  void openConversation(uint32_t id);
  void newConversation();
  void deleteConversation(uint32_t id);
  void saveConversation();
  void openChatList();
  int chatListRows() const;
  void drawChatList(const std::vector<Button>& buttons) const;
  void drawStar(int cx, int cy, int r, bool filled) const;
  void fillCircle(int cx, int cy, int r, bool black) const;
  int drawWrapped(int font, const Rect& rect, const std::string& text, bool centered, int maxLines,
                  EpdFontFamily::Style style = EpdFontFamily::REGULAR) const;
};
