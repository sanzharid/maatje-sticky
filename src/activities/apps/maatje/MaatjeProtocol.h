#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Gemini requests and replies for Maatje, the kids' assistant. Free of Arduino
// and device types so host tests cover it (test/maatje_protocol).
namespace maatje {

// What the child does in the app. Each mode has its own instruction and reply
// schema; Math is generated on the device and never reaches Gemini.
enum class QuizTopic : uint8_t { German = 0, Football = 1, Facts = 2, Math = 3, Count = 4 };

struct Turn {
  bool fromChild;
  std::string text;
};

struct QuizQuestion {
  std::string question;
  std::vector<std::string> choices;  // 3 or 4
  int answer = 0;                    // index into choices
  std::string fact;                  // shown after answering
};

struct StoryPage {
  std::string text;
  std::vector<std::string> choices;  // empty when the story ended
  bool ended = false;
};

struct ChatReply {
  std::string heard;     // what the child said (voice turns)
  std::string reply;     // what Maatje says
  std::string name;      // the child's name, if they just told it
  std::string remember;  // one short harmless fact to remember, if any
};

// --- Prompt context ---------------------------------------------------------

// Everything Gemini should know about the child: the parent-editable profile,
// the name (may be empty) and the remembered facts.
struct Context {
  std::string profile;
  std::string name;
  std::vector<std::string> facts;
  // Pet firmware: who Maatje is right now (the pet's name, stage and mood).
  std::string pet;
};

// The shared system instruction plus the mode-specific part.
std::string chatInstruction(const Context& context);
std::string quizInstruction(const Context& context);
std::string storyInstruction(const Context& context);

// --- Request bodies ---------------------------------------------------------

// A chat turn: earlier turns as text, then the child's new turn as text or, when
// `audioWav` is set, as an inline WAV clip (sent base64-encoded).
std::string buildChatBody(const Context& context, const std::vector<Turn>& history, const std::string& text,
                          const uint8_t* audioWav = nullptr, size_t audioBytes = 0);

// A five-question round. `level` is 1..5; `avoid` lists recent questions.
std::string buildQuizBody(const Context& context, QuizTopic topic, int level, const std::vector<std::string>& avoid);

// The next story page. `turns` alternates the model's earlier pages (as their
// text) and the child's choices; the first turn is the chosen theme.
std::string buildStoryBody(const Context& context, const std::vector<Turn>& turns, int pagesSoFar);

// --- Replies ----------------------------------------------------------------

enum class ParseResult : uint8_t { Ok, ApiError, Blocked, TooLong, Empty, BadJson };

// Pulls the model's text out of a generateContent reply, skipping thought
// parts. On ApiError/Blocked, `message` holds Google's explanation.
ParseResult extractText(const std::string& body, std::string& text, std::string& message);

bool parseChat(const std::string& text, ChatReply& out);
bool parseQuiz(const std::string& text, std::vector<QuizQuestion>& out);
bool parseStory(const std::string& text, StoryPage& out);

// --- Helpers ----------------------------------------------------------------

std::string base64Encode(const uint8_t* data, size_t size);

// Makes model text drawable on the e-ink fonts: drops emoji and other symbols
// outside the Basic Multilingual Plane, variation selectors and zero-width
// joiners, Markdown emphasis and heading marks, and trims whitespace.
std::string cleanForDisplay(const std::string& text);

// Shuffles each question's choices (keeping `answer` pointing at the right
// one): models tend to put the right answer first.
void shuffleChoices(std::vector<QuizQuestion>& questions, uint32_t seed);

// Locally generated sums, `level` 1..kMaxMathLevel: 1 is sums to 20, 5 the
// tables with divisions, 6-8 bigger numbers, missing numbers, "keer gaat voor"
// and three-number sums, with four closer choices. `seed` drives the choices so
// host tests are deterministic. The fact ends with the right answer.
constexpr int kMaxMathLevel = 8;
std::vector<QuizQuestion> makeMathRound(int level, uint32_t seed, int count = 5);

}  // namespace maatje
