#include "MaatjeSound.h"

#include <BoardConfig.h>
#include <Buzzer.h>
#include <Logging.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>

#include "activities/apps/hermes/HermesJobs.h"

namespace maatje {

namespace {

struct Note {
  uint16_t hz;  // 0 = rest
  uint16_t ms;
};

constexpr Note kCorrect[] = {{1047, 70}, {1319, 70}, {1568, 120}};
constexpr Note kWrong[] = {{392, 120}, {0, 40}, {330, 200}};
constexpr Note kFanfare[] = {{784, 90}, {0, 30}, {784, 90}, {0, 30}, {784, 90}, {1047, 300},
                             {0, 60}, {988, 90}, {1047, 90}, {1319, 400}};
constexpr Note kTap[] = {{2093, 25}};

struct Melody {
  const Note* notes;
  uint8_t count;
};

std::atomic<bool> playing{false};

void tuneTask(void* param) {
  const auto* melody = static_cast<const Melody*>(param);
  if (BoardConfig::ACTIVE.audio.buzzer != BoardConfig::PIN_UNASSIGNED) {
    // Deep sleep holds the pad; release it like the recorder does.
    gpio_hold_dis(static_cast<gpio_num_t>(BoardConfig::ACTIVE.audio.buzzer));
  }
  freeink::Buzzer buzzer;
  if (buzzer.begin()) {
    for (uint8_t i = 0; i < melody->count; ++i) {
      const Note& note = melody->notes[i];
      if (note.hz == 0) {
        vTaskDelay(pdMS_TO_TICKS(note.ms));
      } else {
        buzzer.tone(note.hz, note.ms);
      }
    }
    buzzer.end();
  }
  playing = false;
  vTaskDelete(nullptr);
}

}  // namespace

void playTune(const Tune tune) {
  static constexpr Melody kMelodies[] = {
      {kCorrect, sizeof(kCorrect) / sizeof(Note)},
      {kWrong, sizeof(kWrong) / sizeof(Note)},
      {kFanfare, sizeof(kFanfare) / sizeof(Note)},
      {kTap, sizeof(kTap) / sizeof(Note)},
  };
  if (BoardConfig::ACTIVE.audio.buzzer == BoardConfig::PIN_UNASSIGNED) return;
  if (hermes::micBusy()) return;  // the recorder owns the buzzer for its beeps
  bool expected = false;
  if (!playing.compare_exchange_strong(expected, true)) return;
  const auto index = static_cast<uint8_t>(tune);
  if (index >= sizeof(kMelodies) / sizeof(kMelodies[0])) {
    playing = false;
    return;
  }
  if (xTaskCreatePinnedToCore(&tuneTask, "MaatjeTune", 3072, const_cast<Melody*>(&kMelodies[index]), 1, nullptr, 0) !=
      pdPASS) {
    playing = false;
    LOG_ERR("MAATJE", "Failed to start the tune task");
  }
}

}  // namespace maatje
