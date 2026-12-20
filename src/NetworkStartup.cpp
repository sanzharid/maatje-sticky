#include "NetworkStartup.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <Logging.h>
#include <WiFi.h>

#if !defined(SIMULATOR)
#include <esp_heap_caps.h>
#include <sdkconfig.h>
#endif

#include "BleInput.h"
#include "SdCardFontSystem.h"
#include "WifiCredentialStore.h"
#include "activities/RenderLock.h"

namespace {

constexpr size_t MIN_FREE_PSRAM = 256 * 1024;
constexpr size_t MIN_FREE_INTERNAL = 64 * 1024;
constexpr size_t MIN_LARGEST_INTERNAL_BLOCK = 32 * 1024;

struct MemorySnapshot {
  size_t freePsram;
  size_t freeInternal;
  size_t largestInternalBlock;
};

constexpr bool shouldReleaseRenderMemory(const MemorySnapshot& memory) {
  return memory.freePsram < MIN_FREE_PSRAM || memory.freeInternal < MIN_FREE_INTERNAL ||
         memory.largestInternalBlock < MIN_LARGEST_INTERNAL_BLOCK;
}

static_assert(shouldReleaseRenderMemory({0, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK}));
static_assert(shouldReleaseRenderMemory({MIN_FREE_PSRAM - 1, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK}));
static_assert(shouldReleaseRenderMemory({MIN_FREE_PSRAM, MIN_FREE_INTERNAL - 1, MIN_LARGEST_INTERNAL_BLOCK}));
static_assert(shouldReleaseRenderMemory({MIN_FREE_PSRAM, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK - 1}));
static_assert(!shouldReleaseRenderMemory({MIN_FREE_PSRAM, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK}));

MemorySnapshot readMemorySnapshot() {
#if defined(SIMULATOR)
  return {MIN_FREE_PSRAM, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK};
#elif defined(BOARD_HAS_PSRAM) && defined(CONFIG_SPIRAM_USE_MALLOC) && CONFIG_SPIRAM_USE_MALLOC
  constexpr uint32_t INTERNAL_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  return {heap_caps_get_free_size(MALLOC_CAP_SPIRAM), heap_caps_get_free_size(INTERNAL_CAPS),
          heap_caps_get_largest_free_block(INTERNAL_CAPS)};
#else
  return {};
#endif
}

}  // namespace

namespace NetworkStartup {

void logMemory(const char* stage) {
  const auto internal = HalMemory::getInternalHeap();
#if defined(SIMULATOR)
  const HalMemory::HeapStats dma{};  // No hardware DMA heap in the desktop simulator.
#else
  const auto dma = HalMemory::getInternalDmaHeap();
#endif
  const auto psram = HalMemory::getPsramHeap();
  LOG_INF("NET", "%s: internal free=%u largest=%u, DMA free=%u largest=%u, PSRAM free=%u", stage,
          static_cast<unsigned>(internal.freeBytes), static_cast<unsigned>(internal.largestBlockBytes),
          static_cast<unsigned>(dma.freeBytes), static_cast<unsigned>(dma.largestBlockBytes),
          static_cast<unsigned>(psram.freeBytes));
}

void prepare(GfxRenderer& renderer) {
  logMemory("before font reclaim");
  const MemorySnapshot before = readMemorySnapshot();
  if (!shouldReleaseRenderMemory(before)) return;

  {
    RenderLock lock;
    sdFontSystem.releaseLoadedFont(renderer);
    if (auto* fontCache = renderer.getFontCacheManager()) fontCache->clearCache();
  }
  logMemory("after font reclaim");
}

void beginStation(const std::string& ssid, const std::string& password) {
  static bool logged = false;
  if (!logged) {
    logged = true;
    WiFi.onEvent(
        [](arduino_event_id_t, arduino_event_info_t info) {
          LOG_INF("NET", "Wi-Fi station dropped, reason %u", static_cast<unsigned>(info.wifi_sta_disconnected.reason));
        },
        ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { LOG_INF("NET", "Wi-Fi station got an address"); },
                 ARDUINO_EVENT_WIFI_STA_GOT_IP);
  }
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  WiFi.setAutoReconnect(true);
  if (password.empty()) {
    WiFi.begin(ssid.c_str());
  } else {
    WiFi.begin(ssid.c_str(), password.c_str());
  }
}

bool beginSavedNetwork(const size_t attempt) {
  if (WIFI_STORE.getCredentialCount() == 0) WIFI_STORE.loadFromFile();
  const size_t count = WIFI_STORE.getCredentialCount();
  if (count == 0) return false;
  // The last network that worked first, then the rest in saved order.
  const std::string last = WIFI_STORE.getLastConnectedSsid();
  size_t lastIndex = count;
  for (size_t i = 0; i < count; ++i) {
    if (WIFI_STORE.getSsidAt(i).value_or(std::string()) == last) lastIndex = i;
  }
  size_t pick = attempt % count;
  if (lastIndex < count) {
    // Rotate so position 0 is the last one used, keeping the others' order.
    pick = pick == 0 ? lastIndex : (pick <= lastIndex ? pick - 1 : pick);
  }
  const auto credential = WIFI_STORE.getCredentialAt(pick);
  if (!credential) return false;
  if (attempt > 0) {
    WiFi.disconnect(false, false);
    delay(100);
  }
  LOG_INF("NET", "Wi-Fi joining saved network %u of %u", static_cast<unsigned>(attempt % count + 1),
          static_cast<unsigned>(count));
  beginStation(credential->ssid, credential->password);
  return true;
}

bool setMode(GfxRenderer& renderer, const wifi_mode_t mode) {
  if (mode != WIFI_OFF && !bleinput::stop()) {
    LOG_ERR("NET", "Bluetooth stop incomplete; refusing WiFi startup");
    return false;
  }
  logMemory("after BLE stop");
  prepare(renderer);
  const bool started = WiFi.mode(mode);
  logMemory(started ? "WiFi mode ready" : "WiFi mode failed");
  return started;
}

}  // namespace NetworkStartup
