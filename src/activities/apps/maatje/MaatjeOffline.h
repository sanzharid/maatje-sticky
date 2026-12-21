#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MaatjeProtocol.h"

// What Maatje can do without the internet. The pet should stay fun on a phone
// hotspot that fails, in the car, or with no Wi-Fi saved at all:
//  * German vocabulary rounds from a built-in German-Dutch word list;
//  * replays of quiz rounds Gemini made earlier (every online round is cached
//    on the SD card), for Football and Fun facts;
//  * a built-in set of jokes and riddles.
// Maths was already generated on the device (makeMathRound).
//
// Everything here is plain C++ (no Arduino), so the host tests cover it.
namespace maatje::offline {

// Five German vocabulary questions for `level` 1..5. Levels 1-2 ask what a
// German word means in Dutch; from level 3 on, half the questions go the other
// way ("Hoe zeg je ... in het Duits?").
std::vector<QuizQuestion> makeGermanRound(int level, uint32_t seed, int count = 5);

// Number of words in the built-in list (for tests and the docs).
size_t germanWordCount();

// --- Quiz cache -------------------------------------------------------------
// One JSON document per topic: {"rounds":[[{"q","c":[...],"a","f"}, ...], ...]}.

// Returns `cacheJson` with `round` appended, keeping the newest `maxRounds`.
// An empty or broken `cacheJson` starts a new cache.
std::string addToCache(const std::string& cacheJson, const std::vector<QuizQuestion>& round, size_t maxRounds = 8);

// Picks one cached round (seeded), with its choices reshuffled. False when the
// cache holds no usable round.
bool pickFromCache(const std::string& cacheJson, uint32_t seed, std::vector<QuizQuestion>& out);

// --- Jokes and riddles ------------------------------------------------------

// A built-in joke, Dutch, picked by `seed`.
const char* joke(uint32_t seed);
// A built-in riddle with its answer on the last line, Dutch, picked by `seed`.
std::string riddle(uint32_t seed);

}  // namespace maatje::offline
