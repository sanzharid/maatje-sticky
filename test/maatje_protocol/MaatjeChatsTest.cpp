#include <gtest/gtest.h>

#include "MaatjeChats.h"

using maatje::Turn;
namespace chats = maatje::chats;

TEST(MaatjeChats, IndexRoundTrips) {
  chats::Index index;
  index.current = 2;
  index.next = 3;
  index.list = {{2, "Wat eten draken?", 4}, {1, "Hoi", 2}};
  chats::Index back;
  ASSERT_TRUE(chats::parseIndex(chats::serializeIndex(index), back));
  EXPECT_EQ(back.current, 2u);
  EXPECT_EQ(back.next, 3u);
  ASSERT_EQ(back.list.size(), 2u);
  EXPECT_EQ(back.list[0].title, "Wat eten draken?");
  EXPECT_EQ(back.list[0].count, 4);
  EXPECT_EQ(back.list[1].id, 1u);
}

TEST(MaatjeChats, UnknownCurrentBecomesNew) {
  chats::Index back;
  ASSERT_TRUE(chats::parseIndex(R"({"cur":9,"next":2,"list":[{"id":1,"title":"x","n":1}]})", back));
  EXPECT_EQ(back.current, 0u);
  EXPECT_FALSE(chats::parseIndex("not json", back));
}

TEST(MaatjeChats, NextIsAboveEveryId) {
  chats::Index back;
  ASSERT_TRUE(chats::parseIndex(R"({"cur":0,"next":1,"list":[{"id":7,"title":"x","n":1}]})", back));
  EXPECT_EQ(back.next, 8u);
}

TEST(MaatjeChats, ConversationRoundTripsAndCapsLines) {
  chats::Conversation c;
  for (int i = 0; i < 50; ++i) c.lines.push_back(Turn{i % 2 == 0, "regel " + std::to_string(i)});
  c.context = {Turn{true, "Vertel me een mop."}, Turn{false, "Waarom..."}};
  chats::Conversation back;
  ASSERT_TRUE(chats::parseConversation(chats::serializeConversation(c), back));
  ASSERT_EQ(back.lines.size(), chats::kMaxLines);
  EXPECT_EQ(back.lines.back().text, "regel 49");  // the newest are kept
  ASSERT_EQ(back.context.size(), 2u);
  EXPECT_TRUE(back.context[0].fromChild);
}

TEST(MaatjeChats, TitleIsTheChildsFirstLine) {
  EXPECT_EQ(chats::makeTitle({Turn{false, "Hallo!"}, Turn{true, "Hoe groot is een draak?"}}), "Hoe groot is een draak?");
  EXPECT_EQ(chats::makeTitle({Turn{false, "Alleen Maatje"}}), "Alleen Maatje");
  EXPECT_EQ(chats::makeTitle({}), "");
}

TEST(MaatjeChats, LongTitleIsCutAtAWord) {
  const std::string t = chats::makeTitle(
      {Turn{true, "Kun je mij vertellen waarom de lucht blauw is en waarom de zee soms groen lijkt?"}});
  EXPECT_LE(t.size(), chats::kMaxTitleBytes);
  EXPECT_EQ(t.substr(t.size() - 3), "...");
  EXPECT_NE(t[t.size() - 4], ' ');
}

TEST(MaatjeChats, LongTitleNeverSplitsACharacter) {
  const std::string t = chats::makeTitle({Turn{true, std::string(60, 'a') + "\xC3\xA9\xC3\xA9"}});
  EXPECT_LE(t.size(), chats::kMaxTitleBytes);
  // Valid UTF-8 up to the dots: no lone lead byte before "...".
  const auto last = static_cast<unsigned char>(t[t.size() - 4]);
  EXPECT_TRUE(last < 0x80 || (last & 0xC0) == 0x80);
}

TEST(MaatjeChats, TouchMovesToFrontAndDropsOldest) {
  chats::Index index;
  chats::Conversation c{{Turn{true, "hoi"}}, {}};
  for (uint32_t id = 1; id <= chats::kMaxChats; ++id) chats::touch(index, id, c);
  index.current = 1;
  EXPECT_EQ(index.list.front().id, chats::kMaxChats);
  chats::touch(index, 1, c);  // an old one becomes the newest
  EXPECT_EQ(index.list.front().id, 1u);
  EXPECT_EQ(index.current, 1u);
  const auto dropped = chats::touch(index, 99, c);
  ASSERT_EQ(dropped.size(), 1u);
  EXPECT_EQ(dropped[0], 2u);
  EXPECT_EQ(index.list.size(), chats::kMaxChats);
  EXPECT_EQ(index.next, 100u);
}

TEST(MaatjeChats, RemoveClearsCurrent) {
  chats::Index index;
  chats::touch(index, 1, chats::Conversation{{Turn{true, "a"}}, {}});
  chats::touch(index, 2, chats::Conversation{{Turn{true, "b"}}, {}});
  index.current = 2;
  chats::remove(index, 2);
  EXPECT_EQ(index.current, 0u);
  ASSERT_EQ(index.list.size(), 1u);
  EXPECT_EQ(index.list[0].id, 1u);
}
