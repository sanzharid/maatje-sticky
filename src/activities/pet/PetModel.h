#pragma once

#include <cstdint>
#include <string>

// The Maatje pet: an original creature that hatches from an egg and grows up
// over days and weeks. Pure logic (no Arduino), so it is host-testable.
//
// Needs run from 0 to 100 and drift with wall-clock time, also while the
// device sleeps. The pet never dies or runs away: at 0 it only looks sad and
// asks for help. Learning feeds it (every quiz star is food), playing and
// chatting cheer it up, and putting the device to sleep is putting the pet to
// bed (energy refills).
namespace pet {

enum class Stage : uint8_t { Egg, Baby, Kid, Teen, Champ, Count };
enum class Mood : uint8_t { Happy, Okay, Hungry, Bored, Sleepy, Dirty };

// Needs are kept in thousandths of a point so a minute's drift never rounds
// away; points() gives the 0..100 value to show.
constexpr int kUnit = 1000;
constexpr int kMaxNeed = 100 * kUnit;
constexpr int kMaxPoops = 3;
inline int points(const int milli) { return (milli + kUnit / 2) / kUnit; }
constexpr int kEggTapsToHatch = 8;
// Earlier than this the RTC was never set; such times are not trusted.
constexpr int64_t kValidEpoch = 1735689600;  // 2025-01-01

struct State {
  Stage stage = Stage::Egg;
  std::string name;
  int64_t bornAt = 0;     // hatch time (epoch s), 0 = unknown yet
  int64_t updatedAt = 0;  // last time needs were brought up to date
  int64_t nextPoopAt = 0;
  int food = 80 * kUnit;
  int fun = 80 * kUnit;
  int energy = 80 * kUnit;
  uint32_t xp = 0;
  int poops = 0;
  int eggTaps = 0;
  uint32_t goals = 0;  // penalty goals, all time
  uint32_t saves = 0;  // penalties the child stopped
};

// What happened since the last call, for a speech bubble.
struct Event {
  bool grew = false;
  bool pooped = false;
};

// Brings the needs up to `now`. `resting` is true for time the device spent
// asleep (the pet slept too). Untrusted clocks are ignored.
Event advance(State& s, int64_t now, bool resting, uint32_t random);

// Actions. Each returns true when it changed something worth a repaint.
bool tapEgg(State& s, int64_t now);  // true when the egg hatched
void feed(State& s, int stars);      // stars from a quiz round
void cheer(State& s, int amount, int xp);  // amount in points
bool pat(State& s);
bool clean(State& s);
// Re-checks the stage after xp or time changed; true when the pet grew.
bool grow(State& s, int64_t now);

Mood mood(const State& s, int localHour);
int clampNeed(int value);
// Days since hatching, 0 when unknown.
int ageDays(const State& s, int64_t now);

}  // namespace pet
