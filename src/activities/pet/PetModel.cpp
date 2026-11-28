#include "PetModel.h"

#include <algorithm>

namespace pet {

namespace {

// Drift in thousandths of a point per minute. Awake is time on screen;
// resting is time the device slept. A school day (8 h asleep in the bag)
// costs about a quarter of the food bar.
constexpr int kFoodPerMinAwake = 100;     // 6 points an hour
constexpr int kFunPerMinAwake = 83;       // 5 an hour
constexpr int kEnergyPerMinAwake = 133;   // 8 an hour
constexpr int kFoodPerMinResting = 50;    // 3 an hour
constexpr int kFunPerMinResting = 33;     // 2 an hour
constexpr int kEnergyPerMinResting = -200;  // sleep refills 12 an hour
constexpr int kPoopFunPerMin = 17;        // 1 an hour extra per poop
constexpr int64_t kPoopMinSeconds = 3 * 3600;
constexpr int64_t kPoopSpreadSeconds = 2 * 3600;
// Longer gaps (a holiday) count as this much, so the pet is never starved
// on return.
constexpr int64_t kMaxGapSeconds = 36 * 3600;

struct Grow {
  uint32_t xp;
  int days;
};
// What it takes to reach the next stage from Baby, Kid and Teen.
constexpr Grow kGrow[] = {{25, 1}, {90, 4}, {220, 10}};

bool trusted(const int64_t t) { return t >= kValidEpoch; }

int64_t poopDelay(const uint32_t random) {
  return kPoopMinSeconds + static_cast<int64_t>(random % static_cast<uint32_t>(kPoopSpreadSeconds));
}

int64_t clampNeed64(const int64_t value) { return std::max<int64_t>(0, std::min<int64_t>(kMaxNeed, value)); }

}  // namespace

int clampNeed(const int value) { return std::max(0, std::min(kMaxNeed, value)); }

int ageDays(const State& s, const int64_t now) {
  if (!trusted(s.bornAt) || now < s.bornAt) return 0;
  return static_cast<int>((now - s.bornAt) / 86400);
}

Event advance(State& s, const int64_t now, const bool resting, const uint32_t random) {
  Event event;
  if (!trusted(now)) return event;
  if (s.stage != Stage::Egg && !trusted(s.bornAt)) s.bornAt = now;
  if (!trusted(s.updatedAt) || now < s.updatedAt) {
    s.updatedAt = now;
    return event;
  }
  // Whole minutes only; the remainder carries over to the next call.
  const int64_t minutes = std::min(now - s.updatedAt, kMaxGapSeconds) / 60;
  if (minutes <= 0) return event;
  s.updatedAt = now - (now - s.updatedAt) % 60;
  if (s.stage == Stage::Egg) return event;  // an egg only waits to be tapped

  const int food = resting ? kFoodPerMinResting : kFoodPerMinAwake;
  const int fun = (resting ? kFunPerMinResting : kFunPerMinAwake) + s.poops * kPoopFunPerMin;
  const int energy = resting ? kEnergyPerMinResting : kEnergyPerMinAwake;
  s.food = static_cast<int>(clampNeed64(s.food - food * minutes));
  s.fun = static_cast<int>(clampNeed64(s.fun - fun * minutes));
  s.energy = static_cast<int>(clampNeed64(s.energy - energy * minutes));

  if (!trusted(s.nextPoopAt)) s.nextPoopAt = now + poopDelay(random);
  uint32_t r = random;
  while (s.nextPoopAt <= now) {
    if (s.poops < kMaxPoops) {
      ++s.poops;
      event.pooped = true;
    }
    r = r * 1664525u + 1013904223u;
    s.nextPoopAt += poopDelay(r);
  }
  event.grew = grow(s, now);
  return event;
}

bool tapEgg(State& s, const int64_t now) {
  if (s.stage != Stage::Egg) return false;
  if (++s.eggTaps < kEggTapsToHatch) return false;
  s.stage = Stage::Baby;
  s.bornAt = trusted(now) ? now : 0;
  s.updatedAt = trusted(now) ? now : 0;
  s.nextPoopAt = 0;
  s.food = 70 * kUnit;
  s.fun = 90 * kUnit;
  s.energy = 90 * kUnit;
  return true;
}

void feed(State& s, const int stars) {
  if (stars <= 0 || s.stage == Stage::Egg) return;
  s.food = clampNeed(s.food + 8 * kUnit * stars);
  s.fun = clampNeed(s.fun + 2 * kUnit * stars);
  s.xp += static_cast<uint32_t>(stars);
}

void cheer(State& s, const int amount, const int xp) {
  if (s.stage == Stage::Egg) return;
  s.fun = clampNeed(s.fun + amount * kUnit);
  if (xp > 0) s.xp += static_cast<uint32_t>(xp);
}

bool pat(State& s) {
  if (s.stage == Stage::Egg) return false;
  s.fun = clampNeed(s.fun + 2 * kUnit);
  return true;
}

bool clean(State& s) {
  if (s.poops <= 0) return false;
  --s.poops;
  s.fun = clampNeed(s.fun + 4 * kUnit);
  s.xp += 1;
  return true;
}

bool grow(State& s, const int64_t now) {
  if (s.stage == Stage::Egg || s.stage == Stage::Champ) return false;
  const int index = static_cast<int>(s.stage) - static_cast<int>(Stage::Baby);
  const Grow& need = kGrow[index];
  // Without a trusted clock, only xp counts (and twice as much of it).
  const bool timeKnown = trusted(now) && trusted(s.bornAt);
  const bool ready = timeKnown ? (s.xp >= need.xp && ageDays(s, now) >= need.days) : s.xp >= need.xp * 2;
  if (!ready) return false;
  s.stage = static_cast<Stage>(static_cast<int>(s.stage) + 1);
  return true;
}

Mood mood(const State& s, const int localHour) {
  if (s.food < 25 * kUnit) return Mood::Hungry;
  if (s.energy < 20 * kUnit || localHour >= 20 || localHour < 6) return Mood::Sleepy;
  if (s.poops >= 2) return Mood::Dirty;
  if (s.fun < 25 * kUnit) return Mood::Bored;
  if (std::min(s.food, std::min(s.fun, s.energy)) < 45 * kUnit || s.poops > 0) return Mood::Okay;
  return Mood::Happy;
}

}  // namespace pet
