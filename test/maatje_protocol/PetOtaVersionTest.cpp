#include <gtest/gtest.h>

#include "PetOtaVersion.h"

using petota::isNewer;

TEST(PetOtaVersion, NewerReleases) {
  EXPECT_TRUE(isNewer("v1.0.1", "1.0.0"));
  EXPECT_TRUE(isNewer("v1.1.0", "1.0.9"));
  EXPECT_TRUE(isNewer("v2.0.0", "1.9.9"));
  EXPECT_TRUE(isNewer("1.0.10", "1.0.9"));  // numeric, not text, comparison
}

TEST(PetOtaVersion, SameOrOlderIsNotAnUpdate) {
  EXPECT_FALSE(isNewer("v1.0.0", "1.0.0"));
  EXPECT_FALSE(isNewer("v1.0.0", "1.0.1"));
  EXPECT_FALSE(isNewer("v0.9.0", "1.0.0"));
}

TEST(PetOtaVersion, DevBuildsUpdateToTheirRelease) {
  EXPECT_TRUE(isNewer("v1.0.0", "1.0.0-dev-main-abc1234"));
  EXPECT_TRUE(isNewer("v1.0.0", "1.0.0-rc+abc1234"));
  EXPECT_FALSE(isNewer("v1.0.0", "1.0.1-dev-main-abc1234"));
}

TEST(PetOtaVersion, OddTags) {
  EXPECT_FALSE(isNewer("nightly-abc1234", "1.0.0"));
  EXPECT_FALSE(isNewer("v1.1.0-beta", "1.0.0"));  // only real releases
  EXPECT_FALSE(isNewer("", "1.0.0"));
  EXPECT_TRUE(isNewer("v1.0.0", "dev-simulator"));
}
