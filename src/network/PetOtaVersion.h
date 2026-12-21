#pragma once

#include <cstdio>

// Version comparison for the pet firmware's over-the-air updates. Release tags
// look like "v1.2.0"; the running firmware reports "1.2.0" (or a dev/rc build
// with a suffix, such as "1.2.0-dev-main-abc1234"). Header-only so the host
// tests cover it.
namespace petota {

struct SemVer {
  int major = 0;
  int minor = 0;
  int patch = 0;
  bool prerelease = false;  // anything after the three numbers
  bool valid = false;
};

inline SemVer parseVersion(const char* text) {
  SemVer v;
  if (!text) return v;
  if (*text == 'v' || *text == 'V') ++text;
  int consumed = 0;
  if (std::sscanf(text, "%d.%d.%d%n", &v.major, &v.minor, &v.patch, &consumed) != 3) return v;
  v.valid = v.major >= 0 && v.minor >= 0 && v.patch >= 0;
  v.prerelease = text[consumed] != '\0';
  return v;
}

// True when `latestTag` is a newer release than `current`. A dev or rc build of
// the same numbers counts as older than the release, so it updates to it.
inline bool isNewer(const char* latestTag, const char* current) {
  const SemVer latest = parseVersion(latestTag);
  const SemVer running = parseVersion(current);
  if (!latest.valid || latest.prerelease) return false;  // only offer real releases
  if (!running.valid) return true;                       // unknown build: any release is better
  if (latest.major != running.major) return latest.major > running.major;
  if (latest.minor != running.minor) return latest.minor > running.minor;
  if (latest.patch != running.patch) return latest.patch > running.patch;
  return running.prerelease;
}

}  // namespace petota
