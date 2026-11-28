#include <gtest/gtest.h>

#include "PetModel.h"

using pet::kUnit;
using pet::Stage;

namespace {

constexpr int64_t kT0 = 1767225600;  // 2026-01-01
constexpr int64_t kHour = 3600;
constexpr int64_t kDay = 24 * kHour;

pet::State hatched() {
  pet::State s;
  for (int i = 0; i < pet::kEggTapsToHatch; ++i) pet::tapEgg(s, kT0);
  return s;
}

}  // namespace

TEST(PetModel, EggHatchesAfterEnoughTaps) {
  pet::State s;
  for (int i = 0; i < pet::kEggTapsToHatch - 1; ++i) EXPECT_FALSE(pet::tapEgg(s, kT0));
  EXPECT_EQ(s.stage, Stage::Egg);
  EXPECT_TRUE(pet::tapEgg(s, kT0));
  EXPECT_EQ(s.stage, Stage::Baby);
  EXPECT_EQ(s.bornAt, kT0);
}

TEST(PetModel, EggNeedsDoNotDrift) {
  pet::State s;
  s.updatedAt = kT0;
  const int food = s.food;
  pet::advance(s, kT0 + 10 * kHour, true, 1);
  EXPECT_EQ(s.food, food);
  EXPECT_EQ(s.poops, 0);
}

TEST(PetModel, MinuteTicksAddUpLikeOneLongGap) {
  pet::State a = hatched();
  pet::State b = hatched();
  for (int m = 1; m <= 120; ++m) pet::advance(a, kT0 + m * 60, false, 7);
  pet::advance(b, kT0 + 120 * 60, false, 7);
  EXPECT_EQ(a.food, b.food);
  EXPECT_EQ(a.fun, b.fun);
  EXPECT_EQ(a.energy, b.energy);
  EXPECT_EQ(pet::points(a.food), 70 - 12);  // 6 an hour awake
}

TEST(PetModel, SleepRefillsEnergyAndNeedsNeverGoNegative) {
  pet::State s = hatched();
  s.energy = 10 * kUnit;
  pet::advance(s, kT0 + 8 * kHour, true, 3);
  EXPECT_EQ(pet::points(s.energy), 100);
  pet::advance(s, kT0 + 30 * kDay, true, 3);  // a long holiday
  EXPECT_GE(s.food, 0);
  EXPECT_GE(s.fun, 0);
  EXPECT_LE(s.poops, pet::kMaxPoops);
}

TEST(PetModel, UntrustedClockIsIgnored) {
  pet::State s = hatched();
  const int food = s.food;
  pet::advance(s, 1000, false, 1);
  EXPECT_EQ(s.food, food);
}

TEST(PetModel, FeedingAndCleaning) {
  pet::State s = hatched();
  s.food = 10 * kUnit;
  pet::feed(s, 5);
  EXPECT_EQ(pet::points(s.food), 50);
  EXPECT_EQ(s.xp, 5u);
  s.poops = 2;
  EXPECT_TRUE(pet::clean(s));
  EXPECT_EQ(s.poops, 1);
  pet::feed(s, 50);
  EXPECT_EQ(s.food, pet::kMaxNeed);
}

TEST(PetModel, GrowsWithXpAndDays) {
  pet::State s = hatched();
  s.xp = 30;
  EXPECT_FALSE(pet::grow(s, kT0 + kHour));  // too young
  EXPECT_TRUE(pet::grow(s, kT0 + kDay + kHour));
  EXPECT_EQ(s.stage, Stage::Kid);
  s.xp = 1000;
  EXPECT_FALSE(pet::grow(s, kT0 + 2 * kDay));  // a Teen needs 4 days
  EXPECT_TRUE(pet::grow(s, kT0 + 4 * kDay));
  EXPECT_TRUE(pet::grow(s, kT0 + 10 * kDay));
  EXPECT_EQ(s.stage, Stage::Champ);
  EXPECT_FALSE(pet::grow(s, kT0 + 100 * kDay));
}

TEST(PetModel, MoodFollowsTheNeeds) {
  pet::State s = hatched();
  s.food = s.fun = s.energy = 90 * kUnit;
  EXPECT_EQ(pet::mood(s, 15), pet::Mood::Happy);
  EXPECT_EQ(pet::mood(s, 21), pet::Mood::Sleepy);
  s.food = 10 * kUnit;
  EXPECT_EQ(pet::mood(s, 15), pet::Mood::Hungry);
}
