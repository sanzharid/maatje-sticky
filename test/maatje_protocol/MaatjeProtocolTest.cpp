#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "MaatjeProtocol.h"

using maatje::ParseResult;

namespace {

maatje::Context sampleContext() { return maatje::Context{"Hij is 7.", "Sam", {"houdt van pinguins"}}; }

}  // namespace

TEST(MaatjeProtocol, InstructionCarriesProfileNameAndFacts) {
  const std::string text = maatje::chatInstruction(sampleContext());
  EXPECT_NE(text.find("Hij is 7."), std::string::npos);
  EXPECT_NE(text.find("Zijn naam is Sam."), std::string::npos);
  EXPECT_NE(text.find("- houdt van pinguins"), std::string::npos);
}

TEST(MaatjeProtocol, ChatBodyHasHistoryTextAndSchema) {
  const std::vector<maatje::Turn> history{{true, "hoi"}, {false, "hallo!"}};
  const std::string body = maatje::buildChatBody(sampleContext(), history, "wat is 2+2?");
  EXPECT_NE(body.find("\"role\":\"user\",\"parts\":[{\"text\":\"hoi\"}]"), std::string::npos);
  EXPECT_NE(body.find("\"role\":\"model\",\"parts\":[{\"text\":\"hallo!\"}]"), std::string::npos);
  EXPECT_NE(body.find("wat is 2+2?"), std::string::npos);
  EXPECT_NE(body.find("\"remember\":{\"type\":\"STRING\"}"), std::string::npos);
  EXPECT_NE(body.find("\"thinkingLevel\":\"low\""), std::string::npos);
}

TEST(MaatjeProtocol, ChatBodySplicesAudio) {
  const uint8_t wav[] = {'R', 'I', 'F', 'F'};
  const std::string body = maatje::buildChatBody(sampleContext(), {}, "", wav, sizeof(wav));
  EXPECT_NE(body.find("\"mimeType\":\"audio/wav\",\"data\":\"UklGRg==\""), std::string::npos);
  EXPECT_EQ(body.find("@@MAATJE_AUDIO@@"), std::string::npos);
}

TEST(MaatjeProtocol, QuizBodyListsQuestionsToAvoid) {
  const std::string body =
      maatje::buildQuizBody(sampleContext(), maatje::QuizTopic::German, 9, {"Wat is hond in het Duits?"});
  EXPECT_NE(body.find("Moeilijkheid 5 van 5"), std::string::npos);  // clamped
  EXPECT_NE(body.find("Wat is hond in het Duits?"), std::string::npos);
  EXPECT_NE(body.find("\"answer\":{\"type\":\"INTEGER\"}"), std::string::npos);
}

TEST(MaatjeProtocol, Base64MatchesKnownVectors) {
  const auto enc = [](const std::string& s) {
    return maatje::base64Encode(reinterpret_cast<const uint8_t*>(s.data()), s.size());
  };
  EXPECT_EQ(enc(""), "");
  EXPECT_EQ(enc("f"), "Zg==");
  EXPECT_EQ(enc("fo"), "Zm8=");
  EXPECT_EQ(enc("foo"), "Zm9v");
  EXPECT_EQ(enc("foobar"), "Zm9vYmFy");
}

TEST(MaatjeProtocol, CleanDropsEmojiAndMarkdown) {
  EXPECT_EQ(maatje::cleanForDisplay("**Goed zo!** \xF0\x9F\x8E\x89 Fu\xC3\x9F" "ball"), "Goed zo! Fu\xC3\x9F" "ball");
  EXPECT_EQ(maatje::cleanForDisplay("  \xE2\x9A\xBD\xEF\xB8\x8F Doel!  "), "Doel!");
  EXPECT_EQ(maatje::cleanForDisplay("# Kop\nregel"), "Kop\nregel");
}

TEST(MaatjeProtocol, ExtractSkipsThoughtsAndReportsErrors) {
  std::string text;
  std::string message;
  EXPECT_EQ(maatje::extractText(R"({"candidates":[{"content":{"parts":[{"text":"x","thought":true},{"text":"{\"a\":1}"}]},"finishReason":"STOP"}]})",
                                text, message),
            ParseResult::Ok);
  EXPECT_EQ(text, "{\"a\":1}");
  EXPECT_EQ(maatje::extractText(R"({"error":{"code":403,"message":"bad key"}})", text, message),
            ParseResult::ApiError);
  EXPECT_EQ(message, "bad key");
  EXPECT_EQ(maatje::extractText(R"({"candidates":[{"content":{"parts":[]},"finishReason":"SAFETY"}]})", text, message),
            ParseResult::Blocked);
}

TEST(MaatjeProtocol, ParsesChatQuizAndStory) {
  maatje::ChatReply chat;
  ASSERT_TRUE(maatje::parseChat(R"({"heard":"hoi","reply":"Hallo!","name":"Sam","remember":""})", chat));
  EXPECT_EQ(chat.reply, "Hallo!");
  EXPECT_EQ(chat.name, "Sam");

  std::vector<maatje::QuizQuestion> quiz;
  ASSERT_TRUE(maatje::parseQuiz(
      R"({"questions":[{"q":"Hond?","choices":["Hund","Katze","Ball"],"answer":0,"fact":"der Hund"},
                       {"q":"Kapot","choices":["a","b"],"answer":5,"fact":""}]})",
      quiz));
  ASSERT_EQ(quiz.size(), 1u);  // the question with an out-of-range answer is dropped
  EXPECT_EQ(quiz[0].choices[quiz[0].answer], "Hund");

  maatje::StoryPage page;
  ASSERT_TRUE(maatje::parseStory(R"({"text":"Je staat op het strand.","choices":["Links","Rechts"],"end":false})", page));
  EXPECT_FALSE(page.ended);
  EXPECT_EQ(page.choices.size(), 2u);
  ASSERT_TRUE(maatje::parseStory(R"({"text":"Einde.","choices":[],"end":true})", page));
  EXPECT_TRUE(page.ended);
}

TEST(MaatjeProtocol, ShuffleKeepsTheRightAnswer) {
  std::vector<maatje::QuizQuestion> quiz(20);
  for (auto& q : quiz) {
    q.choices = {"goed", "fout1", "fout2"};
    q.answer = 0;
  }
  maatje::shuffleChoices(quiz, 42);
  bool moved = false;
  for (const auto& q : quiz) {
    EXPECT_EQ(q.choices[q.answer], "goed");
    moved = moved || q.answer != 0;
  }
  EXPECT_TRUE(moved);
}

TEST(MaatjeProtocol, MathRoundsAreCorrectAndDistinct) {
  for (int level = 1; level <= maatje::kMaxMathLevel; ++level) {
    for (uint32_t seed = 1; seed < 200; ++seed) {
      const auto round = maatje::makeMathRound(level, seed);
      ASSERT_EQ(round.size(), 5u);
      for (const auto& q : round) {
        ASSERT_EQ(q.choices.size(), level >= 6 ? 4u : 3u) << q.question;
        ASSERT_GE(q.answer, 0);
        std::vector<std::string> sorted = q.choices;
        std::sort(sorted.begin(), sorted.end());
        EXPECT_EQ(std::unique(sorted.begin(), sorted.end()), sorted.end());
        // The fact is "a op b = result": the right choice must be that result.
        const std::string result = q.fact.substr(q.fact.rfind(' ') + 1);
        EXPECT_EQ(q.choices[q.answer], result);
        for (const auto& c : q.choices) EXPECT_GE(std::stoi(c), 0);
      }
    }
  }
}
