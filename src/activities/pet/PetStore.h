#pragma once

#include "PetModel.h"

// The pet on the SD card: /.crosspoint/maatje/pet.json (next to Maatje's own
// state). Delete the file, or use the parent screen, to start with a new egg.
namespace pet {

constexpr const char* kPetPath = "/.crosspoint/maatje/pet.json";

bool load(State& state);  // false (and a fresh egg) when there is no pet yet
void save(const State& state);
void reset();

// Current wall-clock time, or 0 when the clock was never set.
int64_t now();
int localHour();

}  // namespace pet
