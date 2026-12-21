#include "MaatjeChats.h"

#include <ArduinoJson.h>

#include <algorithm>

namespace maatje::chats {

namespace {

void readTurns(JsonArrayConst array, std::vector<Turn>& out, const size_t cap) {
  out.clear();
  for (JsonVariantConst item : array) {
    std::string text = item["t"] | "";
    if (text.empty()) continue;
    out.push_back(Turn{item["c"] | false, std::move(text)});
  }
  if (out.size() > cap) out.erase(out.begin(), out.begin() + static_cast<long>(out.size() - cap));
}

void writeTurns(JsonArray array, const std::vector<Turn>& turns) {
  for (const Turn& turn : turns) {
    JsonObject item = array.add<JsonObject>();
    item["c"] = turn.fromChild;
    item["t"] = turn.text;
  }
}

// Bytes of the UTF-8 character starting at s[i] (1 for a broken byte).
size_t charLength(const std::string& s, const size_t i) {
  const auto c = static_cast<unsigned char>(s[i]);
  size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
  return std::min(n, s.size() - i);
}

}  // namespace

bool parseIndex(const std::string& json, Index& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return false;
  out = Index{};
  out.current = doc["cur"] | 0u;
  out.next = std::max(1u, doc["next"] | 1u);
  for (JsonVariantConst item : doc["list"].as<JsonArrayConst>()) {
    Summary s;
    s.id = item["id"] | 0u;
    if (s.id == 0) continue;
    s.title = item["title"] | "";
    s.count = static_cast<uint16_t>(item["n"] | 0);
    out.next = std::max(out.next, s.id + 1);
    out.list.push_back(std::move(s));
    if (out.list.size() >= kMaxChats) break;
  }
  const bool known = std::any_of(out.list.begin(), out.list.end(), [&](const Summary& s) { return s.id == out.current; });
  if (!known) out.current = 0;
  return true;
}

std::string serializeIndex(const Index& index) {
  JsonDocument doc;
  doc["cur"] = index.current;
  doc["next"] = index.next;
  JsonArray list = doc["list"].to<JsonArray>();
  for (const Summary& s : index.list) {
    JsonObject item = list.add<JsonObject>();
    item["id"] = s.id;
    item["title"] = s.title;
    item["n"] = s.count;
  }
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool parseConversation(const std::string& json, Conversation& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return false;
  readTurns(doc["lines"].as<JsonArrayConst>(), out.lines, kMaxLines);
  readTurns(doc["ctx"].as<JsonArrayConst>(), out.context, kMaxLines);
  return true;
}

std::string serializeConversation(const Conversation& conversation) {
  JsonDocument doc;
  writeTurns(doc["lines"].to<JsonArray>(), conversation.lines);
  writeTurns(doc["ctx"].to<JsonArray>(), conversation.context);
  std::string out;
  serializeJson(doc, out);
  return out;
}

std::string makeTitle(const std::vector<Turn>& lines) {
  std::string text;
  for (const Turn& line : lines) {
    if (line.fromChild && !line.text.empty()) {
      text = line.text;
      break;
    }
  }
  if (text.empty() && !lines.empty()) text = lines.front().text;
  for (char& c : text) {
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  }
  if (text.size() <= kMaxTitleBytes) return text;
  // Cut at the last space that fits (whole UTF-8 characters), then add "...".
  size_t cut = 0;
  size_t lastSpace = 0;
  for (size_t i = 0; i < text.size();) {
    const size_t n = charLength(text, i);
    if (i + n > kMaxTitleBytes - 3) break;
    if (text[i] == ' ') lastSpace = i;
    i += n;
    cut = i;
  }
  if (lastSpace > kMaxTitleBytes / 2) cut = lastSpace;
  text.resize(cut);
  while (!text.empty() && (text.back() == ' ' || text.back() == ',' || text.back() == '.')) text.pop_back();
  return text + "...";
}

std::vector<uint32_t> touch(Index& index, const uint32_t id, const Conversation& conversation) {
  const uint32_t current = index.current;
  remove(index, id);
  index.current = current;
  Summary s;
  s.id = id;
  s.title = makeTitle(conversation.lines);
  s.count = static_cast<uint16_t>(std::min<size_t>(conversation.lines.size(), 0xFFFF));
  index.list.insert(index.list.begin(), std::move(s));
  index.next = std::max(index.next, id + 1);
  std::vector<uint32_t> dropped;
  while (index.list.size() > kMaxChats) {
    dropped.push_back(index.list.back().id);
    if (index.current == index.list.back().id) index.current = 0;
    index.list.pop_back();
  }
  return dropped;
}

void remove(Index& index, const uint32_t id) {
  index.list.erase(std::remove_if(index.list.begin(), index.list.end(), [&](const Summary& s) { return s.id == id; }),
                   index.list.end());
  if (index.current == id) index.current = 0;
}

}  // namespace maatje::chats
