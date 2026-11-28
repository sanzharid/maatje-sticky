#include "PetStore.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>
#include <ctime>

#include "HalStorage.h"
#include "activities/apps/maatje/MaatjeStore.h"

namespace pet {

bool load(State& state) {
  state = State{};
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(kPetPath, doc)) return false;
  const int stage = doc["stage"] | 0;
  state.stage = static_cast<Stage>(std::max(0, std::min(static_cast<int>(Stage::Champ), stage)));
  state.name = doc["name"] | "";
  state.bornAt = doc["born"] | static_cast<int64_t>(0);
  state.updatedAt = doc["updated"] | static_cast<int64_t>(0);
  state.nextPoopAt = doc["poopAt"] | static_cast<int64_t>(0);
  state.food = clampNeed(doc["food"] | state.food);
  state.fun = clampNeed(doc["fun"] | state.fun);
  state.energy = clampNeed(doc["energy"] | state.energy);
  state.xp = doc["xp"] | 0u;
  state.poops = std::max(0, std::min(kMaxPoops, doc["poops"] | 0));
  state.eggTaps = doc["eggTaps"] | 0;
  state.goals = doc["goals"] | 0u;
  state.saves = doc["saves"] | 0u;
  return true;
}

void save(const State& state) {
  Storage.ensureDirectoryExists(MaatjeStore::kFolder);
  JsonDocument doc;
  doc["stage"] = static_cast<int>(state.stage);
  doc["name"] = state.name;
  doc["born"] = state.bornAt;
  doc["updated"] = state.updatedAt;
  doc["poopAt"] = state.nextPoopAt;
  doc["food"] = state.food;
  doc["fun"] = state.fun;
  doc["energy"] = state.energy;
  doc["xp"] = state.xp;
  doc["poops"] = state.poops;
  doc["eggTaps"] = state.eggTaps;
  doc["goals"] = state.goals;
  doc["saves"] = state.saves;
  if (!PersistableStoreBase::writeDocToFile(kPetPath, doc)) LOG_ERR("PET", "Failed to save the pet");
}

void reset() {
  if (Storage.exists(kPetPath)) Storage.remove(kPetPath);
}

int64_t now() {
  const time_t t = time(nullptr);
  return t >= kValidEpoch ? static_cast<int64_t>(t) : 0;
}

int localHour() {
  const time_t t = time(nullptr);
  if (t < kValidEpoch) return 12;  // unknown: treat as daytime
  struct tm local;
  localtime_r(&t, &local);
  return local.tm_hour;
}

}  // namespace pet
