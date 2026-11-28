#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MaatjeProtocol.h"

// Maatje's saved state on the SD card:
//   /.crosspoint/maatje/profiel.txt  what the parent tells Maatje about the
//                                     child; plain text, edit it via File
//                                     Transfer (created with a default)
//   /.crosspoint/maatje/state.json   stars, quiz levels, the child's name, the
//                                     facts Maatje remembers and the chat
//
// The Gemini key and model are App Lab's (AppLabStore): one key for both apps.
class MaatjeStore {
 public:
  static constexpr const char* kFolder = "/.crosspoint/maatje";
  static constexpr const char* kProfilePath = "/.crosspoint/maatje/profiel.txt";
  static constexpr const char* kStatePath = "/.crosspoint/maatje/state.json";
  static constexpr size_t kMaxFacts = 12;
  static constexpr size_t kMaxHistory = 10;   // chat turns kept (both sides)
  static constexpr size_t kMaxRecent = 15;    // quiz questions not to repeat, per topic
  static constexpr int kTopicCount = static_cast<int>(maatje::QuizTopic::Count);

  void load();
  void save() const;

  maatje::Context context() const;
  void rememberFact(const std::string& fact);
  void addHistory(bool fromChild, const std::string& text);
  void addRecent(maatje::QuizTopic topic, const std::string& question);
  // Adjusts the topic level after a round of `total` questions.
  void finishRound(maatje::QuizTopic topic, int correct, int total);

  // Rank index 0..5 from the star count, and the stars needed for the next.
  int rank() const;
  int starsForNextRank() const;

  std::string profile;
  std::string name;
  std::vector<std::string> facts;
  std::vector<maatje::Turn> history;
  std::vector<std::string> recent[kTopicCount];
  uint8_t level[kTopicCount] = {1, 2, 2, 2};
  uint32_t stars = 0;
  uint32_t roundsPlayed = 0;
  uint32_t storiesFinished = 0;
  bool sound = true;
  // Not saved: set by the pet firmware before each visit (see maatje::Context).
  std::string petRole;
};
