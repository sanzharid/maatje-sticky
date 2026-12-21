#include "MaatjeOffline.h"

#include <ArduinoJson.h>

#include <algorithm>

namespace maatje::offline {

namespace {

struct Rng {
  uint32_t state;
  uint32_t next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  // Inclusive range.
  int range(const int lo, const int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
};

struct Word {
  const char* de;
  const char* nl;
  uint8_t level;  // 1..5
  uint8_t group;  // distractors come from the same group, so choices make sense
};

enum Group : uint8_t { Animals, Colours, Numbers, Family, Body, Food, Home, School, Clothes, Verbs, Adjectives, Sport };

// Beginner German for a Dutch-speaking primary school child.
constexpr Word kWords[] = {
    // Level 1: animals, colours, numbers
    {"der Hund", "de hond", 1, Animals},
    {"die Katze", "de kat", 1, Animals},
    {"das Pferd", "het paard", 1, Animals},
    {"die Kuh", "de koe", 1, Animals},
    {"der Vogel", "de vogel", 1, Animals},
    {"die Maus", "de muis", 1, Animals},
    {"der Fisch", "de vis", 1, Animals},
    {"das Schwein", "het varken", 1, Animals},
    {"der Bär", "de beer", 1, Animals},
    {"das Kaninchen", "het konijn", 1, Animals},
    {"rot", "rood", 1, Colours},
    {"blau", "blauw", 1, Colours},
    {"grün", "groen", 1, Colours},
    {"gelb", "geel", 1, Colours},
    {"schwarz", "zwart", 1, Colours},
    {"weiß", "wit", 1, Colours},
    {"braun", "bruin", 1, Colours},
    {"orange", "oranje", 1, Colours},
    {"eins", "een", 1, Numbers},
    {"zwei", "twee", 1, Numbers},
    {"drei", "drie", 1, Numbers},
    {"vier", "vier", 1, Numbers},
    {"fünf", "vijf", 1, Numbers},
    {"sechs", "zes", 1, Numbers},
    {"sieben", "zeven", 1, Numbers},
    {"acht", "acht", 1, Numbers},
    {"neun", "negen", 1, Numbers},
    {"zehn", "tien", 1, Numbers},
    // Level 2: family, body, food
    {"die Mutter", "de moeder", 2, Family},
    {"der Vater", "de vader", 2, Family},
    {"der Bruder", "de broer", 2, Family},
    {"die Schwester", "de zus", 2, Family},
    {"die Oma", "de oma", 2, Family},
    {"der Opa", "de opa", 2, Family},
    {"das Baby", "de baby", 2, Family},
    {"der Freund", "de vriend", 2, Family},
    {"der Kopf", "het hoofd", 2, Body},
    {"die Hand", "de hand", 2, Body},
    {"der Fuß", "de voet", 2, Body},
    {"das Auge", "het oog", 2, Body},
    {"die Nase", "de neus", 2, Body},
    {"der Mund", "de mond", 2, Body},
    {"das Ohr", "het oor", 2, Body},
    {"das Bein", "het been", 2, Body},
    {"das Brot", "het brood", 2, Food},
    {"der Apfel", "de appel", 2, Food},
    {"die Milch", "de melk", 2, Food},
    {"das Wasser", "het water", 2, Food},
    {"der Käse", "de kaas", 2, Food},
    {"das Ei", "het ei", 2, Food},
    {"die Banane", "de banaan", 2, Food},
    {"der Kuchen", "de taart", 2, Food},
    {"das Eis", "het ijsje", 2, Food},
    // Level 3: home, school, clothes, sport
    {"das Haus", "het huis", 3, Home},
    {"die Tür", "de deur", 3, Home},
    {"das Fenster", "het raam", 3, Home},
    {"der Tisch", "de tafel", 3, Home},
    {"der Stuhl", "de stoel", 3, Home},
    {"das Bett", "het bed", 3, Home},
    {"die Küche", "de keuken", 3, Home},
    {"der Garten", "de tuin", 3, Home},
    {"die Schule", "de school", 3, School},
    {"das Buch", "het boek", 3, School},
    {"der Stift", "de pen", 3, School},
    {"die Lehrerin", "de juf", 3, School},
    {"die Tasche", "de tas", 3, School},
    {"das Heft", "het schrift", 3, School},
    {"die Pause", "de pauze", 3, School},
    {"die Hose", "de broek", 3, Clothes},
    {"das Hemd", "het overhemd", 3, Clothes},
    {"die Jacke", "de jas", 3, Clothes},
    {"der Schuh", "de schoen", 3, Clothes},
    {"die Mütze", "de muts", 3, Clothes},
    {"die Socke", "de sok", 3, Clothes},
    {"der Ball", "de bal", 3, Sport},
    {"das Tor", "het doel", 3, Sport},
    {"die Mannschaft", "het team", 3, Sport},
    {"der Torwart", "de keeper", 3, Sport},
    {"das Spiel", "de wedstrijd", 3, Sport},
    {"der Schiedsrichter", "de scheidsrechter", 3, Sport},
    // Level 4: verbs
    {"spielen", "spelen", 4, Verbs},
    {"laufen", "lopen", 4, Verbs},
    {"essen", "eten", 4, Verbs},
    {"trinken", "drinken", 4, Verbs},
    {"schlafen", "slapen", 4, Verbs},
    {"lesen", "lezen", 4, Verbs},
    {"schreiben", "schrijven", 4, Verbs},
    {"singen", "zingen", 4, Verbs},
    {"springen", "springen", 4, Verbs},
    {"schwimmen", "zwemmen", 4, Verbs},
    {"sprechen", "praten", 4, Verbs},
    {"kaufen", "kopen", 4, Verbs},
    {"sehen", "zien", 4, Verbs},
    {"hören", "horen", 4, Verbs},
    {"schießen", "schieten", 4, Verbs},
    // Level 5: adjectives and small phrases
    {"groß", "groot", 5, Adjectives},
    {"klein", "klein", 5, Adjectives},
    {"schnell", "snel", 5, Adjectives},
    {"langsam", "langzaam", 5, Adjectives},
    {"warm", "warm", 5, Adjectives},
    {"kalt", "koud", 5, Adjectives},
    {"lustig", "grappig", 5, Adjectives},
    {"müde", "moe", 5, Adjectives},
    {"hungrig", "hongerig", 5, Adjectives},
    {"stark", "sterk", 5, Adjectives},
    {"schön", "mooi", 5, Adjectives},
    {"Guten Morgen", "goedemorgen", 5, Adjectives},
    {"Danke schön", "dankjewel", 5, Adjectives},
    {"Wie geht's?", "hoe gaat het?", 5, Adjectives},
    {"Tschüss", "doei", 5, Adjectives},
};
constexpr size_t kWordCount = sizeof(kWords) / sizeof(kWords[0]);

// Words with the same answer text as the right one would make two right answers.
bool sameAnswer(const Word& a, const Word& b, const bool toGerman) {
  return toGerman ? std::string(a.de) == b.de : std::string(a.nl) == b.nl;
}

void shuffleQuestion(QuizQuestion& q, Rng& rng) {
  const std::string right = q.choices[static_cast<size_t>(q.answer)];
  for (size_t i = q.choices.size() - 1; i > 0; --i) {
    std::swap(q.choices[i], q.choices[static_cast<size_t>(rng.range(0, static_cast<int>(i)))]);
  }
  for (size_t i = 0; i < q.choices.size(); ++i) {
    if (q.choices[i] == right) q.answer = static_cast<int>(i);
  }
}

constexpr const char* kJokes[] = {
    "Wat zegt een vis als hij ergens tegenaan zwemt? Dam!",
    "Waarom nemen voetballers geen kaartjes mee naar de bioscoop? Ze willen altijd scoren, niet zitten!",
    "Wat is groen en springt van blad naar blad? Een kikker met haast!",
    "Waarom liep de banaan naar de dokter? Hij voelde zich niet zo lekker in zijn schil.",
    "Wat doet een koe als ze zich verveelt? Ze gaat naar de moe-vie!",
    "Wat zegt de ene muur tegen de andere muur? Zullen we samen een hoekje omgaan?",
    "Waarom kan een fiets niet alleen staan? Hij is twee-wieler moe!",
    "Wat is het lievelingsvak van een slang? Sssscheikunde!",
    "Waarom is een draak nooit zijn sleutels kwijt? Hij steekt gewoon een lampje aan met zijn vuur!",
    "Wat krijg je als je een hond kruist met een rekenmachine? Een vriend op wie je kunt rekenen!",
    "Waarom gaat de zon niet naar school? Hij is al heel slim, hij heeft wel een miljoen graden!",
    "Wat zegt een tomaat als hij achterloopt? Wacht op mij, ik ben nog niet rijp!",
    "Hoe noem je een dinosaurus die slaapt? Een dino-snurkus!",
    "Waarom ging de keeper naar de bank? Om zijn ballen te tellen!",
    "Wat is geel en kan niet zwemmen? Een graafmachine!",
};

struct Riddle {
  const char* question;
  const char* answer;
};

constexpr Riddle kRiddles[] = {
    {"Hoe meer je ervan wegneemt, hoe groter het wordt. Wat is het?", "Een gat"},
    {"Het heeft een nek maar geen hoofd. Wat is het?", "Een fles"},
    {"Wat gaat omhoog maar komt nooit naar beneden?", "Je leeftijd"},
    {"Het heeft tanden maar het kan niet bijten. Wat is het?", "Een kam"},
    {"Wat wordt natter hoe meer het droogt?", "Een handdoek"},
    {"Het heeft handen maar kan niet klappen. Wat is het?", "Een klok"},
    {"Wat kun je vangen maar nooit gooien?", "Een verkoudheid"},
    {"Het heeft een bed maar slaapt nooit. Wat is het?", "Een rivier"},
    {"Wat heeft vier poten in de ochtend en slaapt op je bed? Het blaft ook!", "Een hond"},
    {"Het is wit, valt uit de lucht en je kunt er een pop van maken. Wat is het?", "Sneeuw"},
    {"Hoe meer er zijn, hoe minder je ziet. Wat is het?", "Het donker"},
    {"Wat heeft een oog maar kan niet zien?", "Een naald"},
    {"Het rent maar heeft geen benen. Wat is het?", "Water (of de tijd)"},
    {"Het is rond, je trapt het en toch huilt het niet. Wat is het?", "Een voetbal"},
    {"Wat heeft veel sleutels maar opent geen enkele deur?", "Een piano"},
};

}  // namespace

size_t germanWordCount() { return kWordCount; }

std::vector<QuizQuestion> makeGermanRound(const int level, const uint32_t seed, const int count) {
  Rng rng{seed == 0 ? 0x2545F491u : seed};
  const int lv = std::max(1, std::min(5, level));
  // The level's own words plus, for variety, everything below it.
  std::vector<size_t> pool;
  for (size_t i = 0; i < kWordCount; ++i) {
    if (kWords[i].level <= lv) pool.push_back(i);
  }
  // Prefer this level's words: put them in the pool twice.
  for (size_t i = 0; i < kWordCount; ++i) {
    if (kWords[i].level == lv) pool.push_back(i);
  }
  std::vector<size_t> used;
  std::vector<QuizQuestion> round;
  for (int n = 0; n < count && !pool.empty(); ++n) {
    size_t pick = pool[static_cast<size_t>(rng.range(0, static_cast<int>(pool.size()) - 1))];
    for (int guard = 0; guard < 20 && std::find(used.begin(), used.end(), pick) != used.end(); ++guard) {
      pick = pool[static_cast<size_t>(rng.range(0, static_cast<int>(pool.size()) - 1))];
    }
    used.push_back(pick);
    const Word& word = kWords[pick];
    const bool toGerman = lv >= 3 && rng.range(0, 1) == 1;

    QuizQuestion q;
    if (toGerman) {
      q.question = std::string("Hoe zeg je '") + word.nl + "' in het Duits?";
      q.choices.push_back(word.de);
    } else {
      q.question = std::string("Wat betekent '") + word.de + "'?";
      q.choices.push_back(word.nl);
    }
    q.answer = 0;
    // Two wrong answers from the same group (falling back to any word).
    for (int pass = 0; pass < 2 && q.choices.size() < 3; ++pass) {
      for (int guard = 0; guard < 60 && q.choices.size() < 3; ++guard) {
        const Word& other = kWords[static_cast<size_t>(rng.range(0, static_cast<int>(kWordCount) - 1))];
        if (pass == 0 && other.group != word.group) continue;
        if (sameAnswer(other, word, toGerman)) continue;
        const std::string text = toGerman ? other.de : other.nl;
        if (std::find(q.choices.begin(), q.choices.end(), text) != q.choices.end()) continue;
        q.choices.push_back(text);
      }
    }
    q.fact = std::string(word.de) + " = " + word.nl;
    shuffleQuestion(q, rng);
    round.push_back(std::move(q));
  }
  return round;
}

std::string addToCache(const std::string& cacheJson, const std::vector<QuizQuestion>& round, const size_t maxRounds) {
  JsonDocument doc;
  if (cacheJson.empty() || deserializeJson(doc, cacheJson) != DeserializationError::Ok ||
      !doc["rounds"].is<JsonArray>()) {
    doc.clear();
    doc["rounds"].to<JsonArray>();
  }
  JsonArray rounds = doc["rounds"].as<JsonArray>();
  if (!round.empty()) {
    JsonArray item = rounds.add<JsonArray>();
    for (const QuizQuestion& q : round) {
      JsonObject entry = item.add<JsonObject>();
      entry["q"] = q.question;
      JsonArray choices = entry["c"].to<JsonArray>();
      for (const std::string& c : q.choices) choices.add(c);
      entry["a"] = q.answer;
      entry["f"] = q.fact;
    }
  }
  while (rounds.size() > maxRounds) rounds.remove(0);
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool pickFromCache(const std::string& cacheJson, const uint32_t seed, std::vector<QuizQuestion>& out) {
  out.clear();
  if (cacheJson.empty()) return false;
  JsonDocument doc;
  if (deserializeJson(doc, cacheJson) != DeserializationError::Ok) return false;
  JsonArrayConst rounds = doc["rounds"].as<JsonArrayConst>();
  if (rounds.size() == 0) return false;
  Rng rng{seed == 0 ? 0x68E31DA4u : seed};
  const size_t start = static_cast<size_t>(rng.range(0, static_cast<int>(rounds.size()) - 1));
  for (size_t tried = 0; tried < rounds.size() && out.empty(); ++tried) {
    for (JsonObjectConst entry : rounds[(start + tried) % rounds.size()].as<JsonArrayConst>()) {
      QuizQuestion q;
      q.question = entry["q"] | "";
      for (JsonVariantConst c : entry["c"].as<JsonArrayConst>()) q.choices.push_back(c | "");
      q.answer = entry["a"] | -1;
      q.fact = entry["f"] | "";
      if (q.question.empty() || q.choices.size() < 2 || q.answer < 0 ||
          q.answer >= static_cast<int>(q.choices.size())) {
        continue;
      }
      shuffleQuestion(q, rng);
      out.push_back(std::move(q));
    }
  }
  return !out.empty();
}

const char* joke(const uint32_t seed) { return kJokes[seed % (sizeof(kJokes) / sizeof(kJokes[0]))]; }

std::string riddle(const uint32_t seed) {
  const Riddle& r = kRiddles[seed % (sizeof(kRiddles) / sizeof(kRiddles[0]))];
  return std::string(r.question) + "\n\nAntwoord: " + r.answer;
}

}  // namespace maatje::offline
