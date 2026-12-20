#include "MaatjeProtocol.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace maatje {

namespace {

constexpr const char* kAudioPlaceholder = "@@MAATJE_AUDIO@@";

// The child-facing persona. Written in Dutch because the child reads Dutch;
// the rules are what keeps answers short, safe and readable on e-ink.
constexpr const char* kPersona =
    "Je bent Maatje, de vrolijke slimme assistent van een kind. Je woont in een klein e-ink schermpje.\n"
    "Regels:\n"
    "- Praat Nederlands op het niveau van groep 5: korte zinnen, makkelijke woorden.\n"
    "- Wees enthousiast, aardig en eerlijk. Weet je iets niet zeker, zeg dat dan.\n"
    "- Geen emoji, geen Markdown, geen sterretjes, geen links. Alleen gewone tekst.\n"
    "- Veilig: geen enge, gewelddadige of volwassen onderwerpen. Bij verdriet, pesten, ziekte, gevaar of "
    "geheimen: wees lief en zeg dat hij het aan papa, mama of de juf/meester moet vertellen.\n"
    "- Vraag nooit om adres, wachtwoord, telefoonnummer of foto's.\n"
    "- Je kunt niet op internet kijken en weet geen uitslagen of nieuws van vandaag.\n"
    "- Zijn hobby's en lievelingsspel uit het profiel mag je gebruiken in voorbeelden, maar niet elke keer.\n"
    "- Hij leert Duits: strooi af en toe een makkelijk Duits woord met de vertaling erbij.\n";

void appendContext(std::string& out, const Context& context) {
  out += "\nOver het kind (van de ouder):\n";
  out += context.profile.empty() ? std::string("(geen profiel)") : context.profile;
  out += "\n";
  if (!context.name.empty()) {
    out += "Zijn naam is ";
    out += context.name;
    out += ".\n";
  }
  if (!context.facts.empty()) {
    out += "Dit heeft hij je eerder verteld:\n";
    for (const std::string& fact : context.facts) {
      out += "- ";
      out += fact;
      out += "\n";
    }
  }
  if (!context.pet.empty()) {
    out += "\nJouw rol:\n";
    out += context.pet;
    out += "\n";
  }
}

void addText(JsonArray parts, const std::string& text) { parts.add<JsonObject>()["text"] = text; }

void addTurn(JsonArray contents, const bool user, const std::string& text) {
  JsonObject turn = contents.add<JsonObject>();
  turn["role"] = user ? "user" : "model";
  addText(turn["parts"].to<JsonArray>(), text);
}

void setSystem(JsonDocument& doc, const std::string& instruction) {
  addText(doc["systemInstruction"]["parts"].to<JsonArray>(), instruction);
}

JsonObject setConfig(JsonDocument& doc, const int maxTokens, const double temperature) {
  JsonObject config = doc["generationConfig"].to<JsonObject>();
  config["responseMimeType"] = "application/json";
  config["maxOutputTokens"] = maxTokens;
  config["temperature"] = temperature;
  // Low thinking keeps replies quick for a waiting child. The limit covers the
  // thinking too (a few hundred tokens), so it is far above the reply itself.
  config["thinkingConfig"]["thinkingLevel"] = "low";
  return config["responseSchema"].to<JsonObject>();
}

void stringProp(JsonObject props, const char* name) { props[name]["type"] = "STRING"; }

std::string serialize(const JsonDocument& doc) {
  std::string body;
  serializeJson(doc, body);
  return body;
}

const char* topicBrief(const QuizTopic topic) {
  switch (topic) {
    case QuizTopic::German:
      return "Duits voor een beginner. Vraag bijvoorbeeld: 'Wat is ... in het Duits?' of 'Wat betekent ...?'. "
             "Thema's: voetbal, kleuren, getallen, dieren, school, eten, familie, spelletjes, het weer. "
             "Zet in 'fact' het woord met lidwoord (der/die/das) en een mini-zinnetje in het Duits met vertaling.";
    case QuizTopic::Football:
      return "Voetbal: spelregels, posities, het veld, beroemde Nederlandse clubs en spelers, Oranje en het WK. "
             "Alleen vaste feiten, niets over standen, transfers of uitslagen van dit seizoen.";
    case QuizTopic::Facts:
      return "Weetjes: dieren, de ruimte, het lichaam, Nederland, uitvindingen, de natuur, en soms games "
             "(zoals Nintendo). Grappig en verrassend.";
    case QuizTopic::Math:
    case QuizTopic::Count:
      break;
  }
  return "";
}

}  // namespace

// ---------------------------------------------------------------------------
// Instructions

std::string chatInstruction(const Context& context) {
  std::string out = kPersona;
  appendContext(out, context);
  out +=
      "\nJe kletst met hem. Antwoord in hoogstens 4 korte zinnen (onder de 70 woorden), soms met een "
      "wedervraag. Grapjes, raadsels en moppen mag je goed doen.\n"
      "Antwoord als JSON:\n"
      "- heard: wat hij zei (bij geluid: schrijf het netjes op; bij tekst: herhaal kort). Hoorde je niets "
      "duidelijks, laat heard leeg en vraag of hij het nog een keer zegt.\n"
      "- reply: jouw antwoord.\n"
      "- name: alleen als hij nu zijn voornaam vertelt, anders leeg.\n"
      "- remember: alleen als hij iets leuks over zichzelf vertelt dat je moet onthouden (zoals een "
      "lievelingsdier of dat hij een doelpunt maakte), in max 10 woorden; anders leeg. Nooit adressen, "
      "wachtwoorden of geheimen.\n";
  return out;
}

std::string quizInstruction(const Context& context) {
  std::string out = kPersona;
  appendContext(out, context);
  out +=
      "\nJe maakt quizvragen. Elke vraag heeft 3 antwoorden waarvan er precies 1 goed is. Vragen kort "
      "(max 18 woorden), antwoorden heel kort (max 5 woorden). 'answer' is de index (0, 1 of 2) van het "
      "goede antwoord; wissel de plek van het goede antwoord af. 'fact' is een leuk weetje of uitleg van "
      "max 20 woorden. Controleer dat elk antwoord echt klopt.\n";
  return out;
}

std::string storyInstruction(const Context& context) {
  std::string out = kPersona;
  appendContext(out, context);
  out +=
      "\nJe schrijft samen met hem een kies-je-eigen-avontuur waarin HIJ de held is (gebruik zijn naam als "
      "je die weet). Elke pagina is 50 tot 80 woorden, spannend maar nooit eng, met humor. Eindig elke "
      "pagina met een keuze: geef 2 of 3 korte keuzes (max 6 woorden). Na ongeveer 6 pagina's komt een "
      "blij einde: dan is 'end' true en 'choices' leeg. Verzin eigen figuren; gebruik geen bestaande "
      "personages uit games of films.\n";
  return out;
}

// ---------------------------------------------------------------------------
// Bodies

std::string buildChatBody(const Context& context, const std::vector<Turn>& history, const std::string& text,
                          const uint8_t* audioWav, const size_t audioBytes) {
  JsonDocument doc;
  setSystem(doc, chatInstruction(context));
  JsonArray contents = doc["contents"].to<JsonArray>();
  for (const Turn& turn : history) {
    if (!turn.text.empty()) addTurn(contents, turn.fromChild, turn.text);
  }
  JsonObject turn = contents.add<JsonObject>();
  turn["role"] = "user";
  JsonArray parts = turn["parts"].to<JsonArray>();
  const bool audio = audioWav != nullptr && audioBytes > 0;
  if (audio) {
    JsonObject inlineData = parts.add<JsonObject>()["inlineData"].to<JsonObject>();
    inlineData["mimeType"] = "audio/wav";
    inlineData["data"] = kAudioPlaceholder;  // spliced in below, outside the JSON document
  } else {
    addText(parts, text);
  }

  JsonObject schema = setConfig(doc, 4096, 0.8);
  schema["type"] = "OBJECT";
  JsonObject props = schema["properties"].to<JsonObject>();
  stringProp(props, "heard");
  stringProp(props, "reply");
  stringProp(props, "name");
  stringProp(props, "remember");
  schema["required"].add("heard");
  schema["required"].add("reply");

  std::string body = serialize(doc);
  if (audio) {
    // Base64 of a clip is up to ~1 MB: splicing it in avoids a second copy
    // inside the JSON document.
    const size_t at = body.find(kAudioPlaceholder);
    if (at != std::string::npos) body.replace(at, strlen(kAudioPlaceholder), base64Encode(audioWav, audioBytes));
  }
  return body;
}

std::string buildQuizBody(const Context& context, const QuizTopic topic, const int level,
                          const std::vector<std::string>& avoid) {
  JsonDocument doc;
  setSystem(doc, quizInstruction(context));
  std::string ask = "Maak 5 quizvragen. Onderwerp: ";
  ask += topicBrief(topic);
  ask += "\nMoeilijkheid ";
  ask += std::to_string(std::max(1, std::min(5, level)));
  ask += " van 5 (1 = heel makkelijk, 5 = pittig voor groep 5).";
  if (!avoid.empty()) {
    ask += "\nStel deze vragen NIET opnieuw:\n";
    for (const std::string& question : avoid) {
      ask += "- ";
      ask += question;
      ask += "\n";
    }
  }
  addTurn(doc["contents"].to<JsonArray>(), true, ask);

  JsonObject schema = setConfig(doc, 4096, 1.0);
  schema["type"] = "OBJECT";
  JsonObject item = schema["properties"]["questions"].to<JsonObject>();
  item["type"] = "ARRAY";
  JsonObject question = item["items"].to<JsonObject>();
  question["type"] = "OBJECT";
  JsonObject props = question["properties"].to<JsonObject>();
  stringProp(props, "q");
  props["choices"]["type"] = "ARRAY";
  props["choices"]["items"]["type"] = "STRING";
  props["answer"]["type"] = "INTEGER";
  stringProp(props, "fact");
  for (const char* key : {"q", "choices", "answer", "fact"}) question["required"].add(key);
  schema["required"].add("questions");
  return serialize(doc);
}

std::string buildStoryBody(const Context& context, const std::vector<Turn>& turns, const int pagesSoFar) {
  JsonDocument doc;
  setSystem(doc, storyInstruction(context));
  JsonArray contents = doc["contents"].to<JsonArray>();
  for (size_t i = 0; i < turns.size(); ++i) {
    std::string text = turns[i].text;
    if (i == 0 && turns[i].fromChild) text = "Begin een nieuw avontuur. Thema: " + text;
    addTurn(contents, turns[i].fromChild, text);
  }
  if (pagesSoFar >= 6 && !contents.isNull()) {
    // Nudge towards the ending without dropping the child's last choice.
    addTurn(contents, true, "Maak hier nu een blij einde van.");
  }

  JsonObject schema = setConfig(doc, 4096, 1.0);
  schema["type"] = "OBJECT";
  JsonObject props = schema["properties"].to<JsonObject>();
  stringProp(props, "text");
  props["choices"]["type"] = "ARRAY";
  props["choices"]["items"]["type"] = "STRING";
  props["end"]["type"] = "BOOLEAN";
  for (const char* key : {"text", "choices", "end"}) schema["required"].add(key);
  return serialize(doc);
}

// ---------------------------------------------------------------------------
// Replies

ParseResult extractText(const std::string& body, std::string& text, std::string& message) {
  text.clear();
  message.clear();
  JsonDocument doc;
  if (deserializeJson(doc, body)) return ParseResult::BadJson;
  if (doc["error"].is<JsonObjectConst>()) {
    message = doc["error"]["message"] | "";
    return ParseResult::ApiError;
  }
  const char* blockReason = doc["promptFeedback"]["blockReason"] | "";
  if (blockReason[0] != '\0') {
    message = blockReason;
    return ParseResult::Blocked;
  }
  JsonVariantConst candidate = doc["candidates"][0];
  for (JsonVariantConst part : candidate["content"]["parts"].as<JsonArrayConst>()) {
    if (part["thought"] | false) continue;
    text += part["text"] | "";
  }
  const std::string finish = candidate["finishReason"] | "";
  if (finish == "MAX_TOKENS") return ParseResult::TooLong;
  if (finish == "SAFETY" || finish == "RECITATION" || finish == "PROHIBITED_CONTENT" || finish == "BLOCKLIST") {
    message = finish;
    return ParseResult::Blocked;
  }
  return text.empty() ? ParseResult::Empty : ParseResult::Ok;
}

bool parseChat(const std::string& text, ChatReply& out) {
  JsonDocument doc;
  if (deserializeJson(doc, text)) return false;
  out.heard = cleanForDisplay(doc["heard"] | "");
  out.reply = cleanForDisplay(doc["reply"] | "");
  out.name = cleanForDisplay(doc["name"] | "");
  out.remember = cleanForDisplay(doc["remember"] | "");
  if (out.name.size() > 24) out.name.clear();
  if (out.remember.size() > 120) out.remember.clear();
  return !out.reply.empty();
}

bool parseQuiz(const std::string& text, std::vector<QuizQuestion>& out) {
  out.clear();
  JsonDocument doc;
  if (deserializeJson(doc, text)) return false;
  for (JsonVariantConst item : doc["questions"].as<JsonArrayConst>()) {
    QuizQuestion question;
    question.question = cleanForDisplay(item["q"] | "");
    for (JsonVariantConst choice : item["choices"].as<JsonArrayConst>()) {
      std::string c = cleanForDisplay(choice | "");
      if (!c.empty() && question.choices.size() < 4) question.choices.push_back(std::move(c));
    }
    question.answer = item["answer"] | -1;
    question.fact = cleanForDisplay(item["fact"] | "");
    // Drop malformed questions instead of showing a broken one.
    if (question.question.empty() || question.choices.size() < 2 || question.answer < 0 ||
        question.answer >= static_cast<int>(question.choices.size())) {
      continue;
    }
    out.push_back(std::move(question));
    if (out.size() >= 8) break;
  }
  return !out.empty();
}

bool parseStory(const std::string& text, StoryPage& out) {
  JsonDocument doc;
  if (deserializeJson(doc, text)) return false;
  out.text = cleanForDisplay(doc["text"] | "");
  out.choices.clear();
  for (JsonVariantConst choice : doc["choices"].as<JsonArrayConst>()) {
    std::string c = cleanForDisplay(choice | "");
    if (!c.empty() && out.choices.size() < 3) out.choices.push_back(std::move(c));
  }
  out.ended = (doc["end"] | false) || out.choices.empty();
  if (out.ended) out.choices.clear();
  return !out.text.empty();
}

// ---------------------------------------------------------------------------
// Helpers

std::string base64Encode(const uint8_t* data, const size_t size) {
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < size; i += 3) {
    const uint32_t n = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8) | data[i + 2];
    out += kAlphabet[(n >> 18) & 63];
    out += kAlphabet[(n >> 12) & 63];
    out += kAlphabet[(n >> 6) & 63];
    out += kAlphabet[n & 63];
  }
  if (i < size) {
    uint32_t n = uint32_t{data[i]} << 16;
    if (i + 1 < size) n |= uint32_t{data[i + 1]} << 8;
    out += kAlphabet[(n >> 18) & 63];
    out += kAlphabet[(n >> 12) & 63];
    out += i + 1 < size ? kAlphabet[(n >> 6) & 63] : '=';
    out += '=';
  }
  return out;
}

std::string cleanForDisplay(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    const auto c = static_cast<uint8_t>(text[i]);
    size_t len = 1;
    uint32_t cp = c;
    if (c >= 0xF0) {
      len = 4;
    } else if (c >= 0xE0) {
      len = 3;
    } else if (c >= 0xC0) {
      len = 2;
    }
    if (i + len > text.size()) break;  // truncated sequence at the end
    if (len == 3) {
      cp = ((c & 0x0F) << 12) | ((static_cast<uint8_t>(text[i + 1]) & 0x3F) << 6) |
           (static_cast<uint8_t>(text[i + 2]) & 0x3F);
    }
    bool keep = true;
    if (len == 4) keep = false;                                // emoji and other astral symbols
    if (len == 3 && cp >= 0x2600 && cp <= 0x27BF) keep = false;  // dingbats, misc symbols
    if (len == 3 && (cp == 0x200D || cp == 0xFE0F || cp == 0xFE0E || cp == 0x20E3)) keep = false;
    if (len == 1 && (c == '*' || c == '#' || c == '_' || c == '`')) keep = false;  // Markdown marks
    if (len == 1 && c == '\r') keep = false;
    if (keep) out.append(text, i, len);
    i += len;
  }
  // Collapse the double spaces left behind and trim.
  std::string collapsed;
  collapsed.reserve(out.size());
  for (const char ch : out) {
    if (ch == ' ' && !collapsed.empty() && collapsed.back() == ' ') continue;
    collapsed += ch;
  }
  const size_t first = collapsed.find_first_not_of(" \n\t");
  if (first == std::string::npos) return {};
  const size_t last = collapsed.find_last_not_of(" \n\t");
  return collapsed.substr(first, last - first + 1);
}

// ---------------------------------------------------------------------------
// Local sums

namespace {

struct Rng {
  uint32_t state;
  uint32_t next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  int range(const int lo, const int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
};

}  // namespace

void shuffleChoices(std::vector<QuizQuestion>& questions, const uint32_t seed) {
  Rng rng{seed == 0 ? 0x2545F491u : seed};
  for (QuizQuestion& q : questions) {
    if (q.answer < 0 || q.answer >= static_cast<int>(q.choices.size())) continue;
    const std::string right = q.choices[static_cast<size_t>(q.answer)];
    for (size_t i = q.choices.size() - 1; i > 0; --i) {
      std::swap(q.choices[i], q.choices[static_cast<size_t>(rng.range(0, static_cast<int>(i)))]);
    }
    for (size_t i = 0; i < q.choices.size(); ++i) {
      if (q.choices[i] == right) {
        q.answer = static_cast<int>(i);
        break;
      }
    }
  }
}

std::vector<QuizQuestion> makeMathRound(const int level, const uint32_t seed, const int count) {
  Rng rng{seed == 0 ? 0x9E3779B9u : seed};
  const int lv = std::max(1, std::min(5, level));
  std::vector<QuizQuestion> round;
  round.reserve(static_cast<size_t>(count));
  for (int n = 0; n < count; ++n) {
    int a = 0;
    int b = 0;
    int result = 0;
    char op = '+';
    // Level 1: sums to 20. 2: + and - to 100. 3: tables 1-5 and 10.
    // 4: all tables 1-10. 5: tables and divisions mixed.
    int kind = 0;
    if (lv == 1) kind = 0;
    if (lv == 2) kind = rng.range(0, 1);
    if (lv == 3 || lv == 4) kind = 2;
    if (lv == 5) kind = rng.range(2, 3);
    if (kind == 0) {
      const int limit = lv == 1 ? 20 : 100;
      a = rng.range(1, limit - 1);
      b = rng.range(1, limit - a);
      result = a + b;
      op = '+';
    } else if (kind == 1) {
      a = rng.range(10, 100);
      b = rng.range(1, a);
      result = a - b;
      op = '-';
    } else if (kind == 2) {
      static constexpr int kEasy[] = {1, 2, 3, 4, 5, 10};
      a = lv == 3 ? kEasy[rng.range(0, 5)] : rng.range(2, 10);
      b = rng.range(1, 10);
      result = a * b;
      op = 'x';
    } else {
      b = rng.range(2, 10);
      result = rng.range(1, 10);
      a = b * result;
      op = ':';
    }
    QuizQuestion q;
    q.question = std::to_string(a) + " " + op + " " + std::to_string(b) + " = ?";
    std::vector<int> options{result};
    const int spread = op == 'x' || op == ':' ? std::max(2, b) : 10;
    int guard = 0;
    while (options.size() < 3 && guard++ < 50) {
      int wrong = result + (rng.range(0, 1) ? 1 : -1) * rng.range(1, spread);
      if (guard > 30) wrong = result + static_cast<int>(options.size()) + guard;
      if (wrong < 0 || std::find(options.begin(), options.end(), wrong) != options.end()) continue;
      options.push_back(wrong);
    }
    // Shuffle so the right answer moves around.
    for (size_t i = options.size() - 1; i > 0; --i) {
      std::swap(options[i], options[static_cast<size_t>(rng.range(0, static_cast<int>(i)))]);
    }
    for (size_t i = 0; i < options.size(); ++i) {
      if (options[i] == result) q.answer = static_cast<int>(i);
      q.choices.push_back(std::to_string(options[i]));
    }
    q.fact = std::to_string(a) + " " + op + " " + std::to_string(b) + " = " + std::to_string(result);
    round.push_back(std::move(q));
  }
  return round;
}

}  // namespace maatje
