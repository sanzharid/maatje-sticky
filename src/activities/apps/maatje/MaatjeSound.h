#pragma once

#include <cstdint>

// Short buzzer tunes for Maatje (right answer, wrong answer, fanfare). Each
// plays on its own short-lived task so the UI never waits for the notes; a
// tune that starts while another plays, or while the microphone records, is
// skipped.
namespace maatje {

enum class Tune : uint8_t { Correct, Wrong, Fanfare, Tap };

void playTune(Tune tune);

}  // namespace maatje
