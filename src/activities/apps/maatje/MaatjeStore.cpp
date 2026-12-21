#include "MaatjeStore.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>

#include "HalStorage.h"

namespace {

constexpr size_t kMaxProfileBytes = 4000;
constexpr size_t kMaxTurnBytes = 1200;

// Written on first start as a template; the parent edits it on the SD card
// (File Transfer) with the child's age, class, hobbies and favourite game.
constexpr const char* kDefaultProfile =
    "Schrijf hier iets over het kind, bijvoorbeeld:\n"
    "Leeftijd en groep op school.\n"
    "Hobby's, favoriete sport en spelletjes.\n"
    "Welke taal het kind extra leert.\n";

constexpr uint32_t kRankStars[] = {0, 15, 40, 80, 140, 220};
constexpr int kRankCount = static_cast<int>(sizeof(kRankStars) / sizeof(kRankStars[0]));

// Maths (made on the device) goes further than the Gemini quizzes.
int maxLevel(const maatje::QuizTopic topic) { return topic == maatje::QuizTopic::Math ? maatje::kMaxMathLevel : 5; }

void pushCapped(std::vector<std::string>& list, const std::string& value, const size_t cap) {
  if (value.empty()) return;
  list.erase(std::remove(list.begin(), list.end(), value), list.end());
  list.push_back(value);
  if (list.size() > cap) list.erase(list.begin(), list.begin() + static_cast<long>(list.size() - cap));
}

}  // namespace

void MaatjeStore::load() {
  Storage.ensureDirectoryExists(kFolder);
  profile.clear();
  if (!Storage.exists(kProfilePath) || !Storage.readFileToString("MAATJE", kProfilePath, kMaxProfileBytes, profile)) {
    profile = kDefaultProfile;
    if (!Storage.writeFile(kProfilePath, String(kDefaultProfile))) LOG_ERR("MAATJE", "Cannot write the profile");
  }

  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(kStatePath, doc)) return;
  name = doc["name"] | "";
  stars = doc["stars"] | 0u;
  roundsPlayed = doc["rounds"] | 0u;
  storiesFinished = doc["stories"] | 0u;
  sound = doc["sound"] | true;
  facts.clear();
  for (JsonVariantConst fact : doc["facts"].as<JsonArrayConst>()) pushCapped(facts, fact | "", kMaxFacts);
  history.clear();
  for (JsonVariantConst turn : doc["chat"].as<JsonArrayConst>()) {
    if (history.size() >= kMaxHistory) break;
    history.push_back(maatje::Turn{turn["c"] | false, std::string(turn["t"] | "")});
  }
  JsonArrayConst levels = doc["levels"].as<JsonArrayConst>();
  for (int i = 0; i < kTopicCount; ++i) {
    const int value = levels[i] | static_cast<int>(level[i]);
    level[i] = static_cast<uint8_t>(std::max(1, std::min(maxLevel(static_cast<maatje::QuizTopic>(i)), value)));
    recent[i].clear();
    for (JsonVariantConst q : doc["recent"][i].as<JsonArrayConst>()) pushCapped(recent[i], q | "", kMaxRecent);
  }
}

void MaatjeStore::save() const {
  JsonDocument doc;
  doc["name"] = name;
  doc["stars"] = stars;
  doc["rounds"] = roundsPlayed;
  doc["stories"] = storiesFinished;
  doc["sound"] = sound;
  JsonArray factArray = doc["facts"].to<JsonArray>();
  for (const std::string& fact : facts) factArray.add(fact);
  JsonArray chat = doc["chat"].to<JsonArray>();
  for (const maatje::Turn& turn : history) {
    JsonObject item = chat.add<JsonObject>();
    item["c"] = turn.fromChild;
    item["t"] = turn.text;
  }
  JsonArray levels = doc["levels"].to<JsonArray>();
  JsonArray recentArray = doc["recent"].to<JsonArray>();
  for (int i = 0; i < kTopicCount; ++i) {
    levels.add(level[i]);
    JsonArray list = recentArray.add<JsonArray>();
    for (const std::string& q : recent[i]) list.add(q);
  }
  if (!PersistableStoreBase::writeDocToFile(kStatePath, doc)) LOG_ERR("MAATJE", "Failed to save state");
}

maatje::Context MaatjeStore::context() const { return maatje::Context{profile, name, facts, petRole}; }

void MaatjeStore::rememberFact(const std::string& fact) { pushCapped(facts, fact, kMaxFacts); }

void MaatjeStore::addHistory(const bool fromChild, const std::string& text) {
  if (text.empty()) return;
  history.push_back(maatje::Turn{fromChild, text.size() > kMaxTurnBytes ? text.substr(0, kMaxTurnBytes) : text});
  if (history.size() > kMaxHistory) {
    history.erase(history.begin(), history.begin() + static_cast<long>(history.size() - kMaxHistory));
  }
  // Gemini expects the conversation to start with a user turn.
  while (!history.empty() && !history.front().fromChild) history.erase(history.begin());
}

void MaatjeStore::addRecent(const maatje::QuizTopic topic, const std::string& question) {
  const int i = static_cast<int>(topic);
  if (i < 0 || i >= kTopicCount) return;
  pushCapped(recent[i], question, kMaxRecent);
}

void MaatjeStore::finishRound(const maatje::QuizTopic topic, const int correct, const int total) {
  const int i = static_cast<int>(topic);
  if (i < 0 || i >= kTopicCount || total <= 0) return;
  ++roundsPlayed;
  if (correct * 5 >= total * 4) {
    level[i] = static_cast<uint8_t>(std::min(maxLevel(topic), level[i] + 1));
  } else if (correct * 5 <= total * 2) {
    level[i] = static_cast<uint8_t>(std::max(1, level[i] - 1));
  }
}

int MaatjeStore::rank() const {
  int r = 0;
  for (int i = 0; i < kRankCount; ++i) {
    if (stars >= kRankStars[i]) r = i;
  }
  return r;
}

int MaatjeStore::starsForNextRank() const {
  const int next = rank() + 1;
  return next < kRankCount ? static_cast<int>(kRankStars[next] - stars) : 0;
}
