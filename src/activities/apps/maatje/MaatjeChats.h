#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "MaatjeProtocol.h"

// Maatje's saved conversations, like the chat list of a chatbot app.
//
//   /.crosspoint/maatje/chats/index.json   {"cur":3,"next":4,"list":[{"id":3,"title":"...","n":12}]}
//                                          newest first
//   /.crosspoint/maatje/chats/<id>.json    {"lines":[{"c":true,"t":"..."}],"ctx":[{"c":true,"t":"..."}]}
//
// "lines" is what the chat shows; "ctx" is what Gemini gets as the history
// (the same turns, except that tiles like Joke send a different prompt than
// the line they show). This file only turns them into JSON and back; the
// activity reads and writes the files.
namespace maatje::chats {

constexpr size_t kMaxChats = 12;      // older ones are dropped
constexpr size_t kMaxLines = 40;      // shown lines kept per conversation
constexpr size_t kMaxTitleBytes = 48;

struct Summary {
  uint32_t id = 0;
  std::string title;
  uint16_t count = 0;  // lines in the conversation
};

struct Index {
  uint32_t current = 0;  // 0 = a new conversation that isn't saved yet
  uint32_t next = 1;
  std::vector<Summary> list;  // newest first
};

struct Conversation {
  std::vector<Turn> lines;
  std::vector<Turn> context;
};

bool parseIndex(const std::string& json, Index& out);
std::string serializeIndex(const Index& index);
bool parseConversation(const std::string& json, Conversation& out);
std::string serializeConversation(const Conversation& conversation);

// The first thing the child said, cut at a word to fit a list row.
std::string makeTitle(const std::vector<Turn>& lines);

// Puts `id` at the front with a fresh title and count (adding it if new) and
// drops the oldest past kMaxChats. Returns the ids that were dropped.
std::vector<uint32_t> touch(Index& index, uint32_t id, const Conversation& conversation);
void remove(Index& index, uint32_t id);

}  // namespace maatje::chats
