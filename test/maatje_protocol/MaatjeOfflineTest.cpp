#include <gtest/gtest.h>

#include <set>

#include "MaatjeOffline.h"

using maatje::QuizQuestion;
namespace offline = maatje::offline;

TEST(MaatjeOffline, GermanRoundsAreWellFormedOnEveryLevel) {
  EXPECT_GE(offline::germanWordCount(), 100u);
  for (int level = 1; level <= 5; ++level) {
    for (uint32_t seed = 1; seed < 200; ++seed) {
      const auto round = offline::makeGermanRound(level, seed);
      ASSERT_EQ(round.size(), 5u);
      std::set<std::string> questions;
      for (const QuizQuestion& q : round) {
        questions.insert(q.question);
        ASSERT_EQ(q.choices.size(), 3u) << q.question;
        ASSERT_GE(q.answer, 0);
        ASSERT_LT(q.answer, 3);
        // No duplicate choices, so there is exactly one right answer.
        std::set<std::string> unique(q.choices.begin(), q.choices.end());
        EXPECT_EQ(unique.size(), 3u) << q.question;
        EXPECT_FALSE(q.fact.empty());
      }
      EXPECT_GE(questions.size(), 4u);  // repeats are rare
    }
  }
}

TEST(MaatjeOffline, LowLevelsOnlyAskForTheMeaning) {
  for (uint32_t seed = 1; seed < 50; ++seed) {
    for (const QuizQuestion& q : offline::makeGermanRound(1, seed)) {
      EXPECT_EQ(q.question.rfind("Wat betekent", 0), 0u) << q.question;
    }
  }
}

TEST(MaatjeOffline, RightAnswerMovesAround) {
  std::set<int> positions;
  for (uint32_t seed = 1; seed < 50; ++seed) {
    for (const QuizQuestion& q : offline::makeGermanRound(2, seed)) positions.insert(q.answer);
  }
  EXPECT_EQ(positions.size(), 3u);
}

TEST(MaatjeOffline, CacheRoundTripsAndKeepsTheNewestRounds) {
  std::string cache;
  for (int i = 0; i < 10; ++i) {
    QuizQuestion q;
    q.question = "Vraag " + std::to_string(i);
    q.choices = {"a", "b", "c"};
    q.answer = 1;
    q.fact = "feit";
    cache = offline::addToCache(cache, {q}, 3);
  }
  std::set<std::string> seen;
  for (uint32_t seed = 1; seed < 100; ++seed) {
    std::vector<QuizQuestion> round;
    ASSERT_TRUE(offline::pickFromCache(cache, seed, round));
    ASSERT_EQ(round.size(), 1u);
    EXPECT_EQ(round[0].choices[static_cast<size_t>(round[0].answer)], "b");
    seen.insert(round[0].question);
  }
  EXPECT_EQ(seen, (std::set<std::string>{"Vraag 7", "Vraag 8", "Vraag 9"}));
}

TEST(MaatjeOffline, BrokenOrEmptyCacheGivesNothing) {
  std::vector<QuizQuestion> round;
  EXPECT_FALSE(offline::pickFromCache("", 1, round));
  EXPECT_FALSE(offline::pickFromCache("{not json", 1, round));
  EXPECT_FALSE(offline::pickFromCache(R"({"rounds":[[{"q":"x","c":["a"],"a":3}]]})", 1, round));
  // A broken cache is replaced rather than kept.
  EXPECT_EQ(offline::addToCache("{not json", {}), R"({"rounds":[]})");
}

TEST(MaatjeOffline, JokesAndRiddles) {
  for (uint32_t seed = 0; seed < 40; ++seed) {
    EXPECT_GT(std::string(offline::joke(seed)).size(), 10u);
    EXPECT_NE(offline::riddle(seed).find("Antwoord: "), std::string::npos);
  }
}
