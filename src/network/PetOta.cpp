#include "PetOta.h"

// Only the pet firmware updates itself from GitHub Releases.
#if MAATJE_PET

#include <Logging.h>
#include <ReleaseJsonParser.h>
#include <esp_app_desc.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_https_ota.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <new>

#include "NetResolve.h"
#include "PetOtaVersion.h"
#include "WifiPowerSaveGuard.h"

#ifndef PET_OTA_REPO
#define PET_OTA_REPO "sanzharid/maatje-sticky"
#endif

namespace petota {

namespace {

constexpr const char* kLatestUrl = "https://api.github.com/repos/" PET_OTA_REPO "/releases/latest";
constexpr const char* kUserAgent = "StickyDragon-OTA/" CROSSPOINT_VERSION;
// The project name in the app header of firmware built by the release workflow.
constexpr const char* kReleaseProject = "maatje-sticky";
// TLS with certificate checks runs deep (see GeminiJob).
constexpr uint32_t kTaskStackBytes = 20 * 1024;
constexpr int kTimeoutMs = 30000;
constexpr int kReadChunk = 1024;

SemaphoreHandle_t lockHandle() {
  static SemaphoreHandle_t handle = xSemaphoreCreateMutex();
  return handle;
}

struct Locked {
  Locked() { xSemaphoreTake(lockHandle(), portMAX_DELAY); }
  ~Locked() { xSemaphoreGive(lockHandle()); }
};

Status g_status;
std::string g_firmwareUrl;
std::atomic<bool> g_busy{false};

void setState(const State state, const char* error = "") {
  Locked lock;
  g_status.state = state;
  g_status.error = error;
}

void checkTask(void*) {
  WifiPowerSaveGuard psGuard;
  if (!netresolve::ensureResolvable("api.github.com")) {
    setState(State::Failed, "no DNS");
    g_busy = false;
    vTaskDelete(nullptr);
    return;
  }
  esp_http_client_config_t config = {};
  config.url = kLatestUrl;
  config.timeout_ms = kTimeoutMs;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.user_agent = kUserAgent;
  config.buffer_size = 4096;
  config.buffer_size_tx = 1024;
  esp_http_client_handle_t client = esp_http_client_init(&config);
  auto parser = std::unique_ptr<ReleaseJsonParser>(new (std::nothrow) ReleaseJsonParser());
  const char* error = "";
  if (!client || !parser) {
    error = "out of memory";
  } else {
    esp_http_client_set_header(client, "Accept", "application/vnd.github+json");
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
      LOG_ERR("OTA", "Release lookup failed: %s", esp_err_to_name(err));
      error = "cannot reach GitHub";
    } else {
      esp_http_client_fetch_headers(client);
      const int status = esp_http_client_get_status_code(client);
      if (status == 404) {
        error = "no release yet";
      } else if (status != 200) {
        LOG_ERR("OTA", "Release lookup: HTTP %d", status);
        error = "GitHub refused";
      } else {
        char chunk[kReadChunk];
        int got = 0;
        while ((got = esp_http_client_read(client, chunk, sizeof(chunk))) > 0) parser->feed(chunk, got);
        if (got < 0) error = "download cut short";
      }
      esp_http_client_close(client);
    }
  }
  if (client) esp_http_client_cleanup(client);

  if (!*error) {
    if (!parser->foundTag() || !parser->foundFirmware()) {
      error = "release has no firmware.bin";
    } else {
      const std::string tag = parser->getTagName();
      const bool newer = isNewer(tag.c_str(), CROSSPOINT_VERSION);
      LOG_INF("OTA", "Latest release %s, running %s: %s", tag.c_str(), CROSSPOINT_VERSION,
              newer ? "update available" : "up to date");
      Locked lock;
      g_status.latest = tag;
      g_firmwareUrl = parser->getFirmwareUrl();
      g_status.state = newer ? State::Available : State::UpToDate;
      g_status.error = "";
    }
  }
  if (*error) {
    LOG_ERR("OTA", "Update check failed: %s", error);
    setState(State::Failed, error);
  }
  g_busy = false;
  vTaskDelete(nullptr);
}

void installTask(void*) {
  WifiPowerSaveGuard psGuard;
  std::string url;
  {
    Locked lock;
    url = g_firmwareUrl;
  }
  esp_http_client_config_t http = {};
  http.url = url.c_str();
  http.timeout_ms = kTimeoutMs;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.user_agent = kUserAgent;
  http.keep_alive_enable = true;
  // GitHub answers with a redirect to its download host; the signed URL in the
  // Location header is long, so give the header buffers room.
  http.buffer_size = 6144;
  http.buffer_size_tx = 2048;
  http.max_redirection_count = 5;
  esp_https_ota_config_t config = {};
  config.http_config = &http;

  const char* error = "";
  esp_https_ota_handle_t handle = nullptr;
  esp_err_t err = esp_https_ota_begin(&config, &handle);
  if (err != ESP_OK) {
    LOG_ERR("OTA", "Download start failed: %s", esp_err_to_name(err));
    error = "cannot download";
  } else {
    esp_app_desc_t incoming = {};
    if (esp_https_ota_get_img_desc(handle, &incoming) == ESP_OK) {
      const esp_app_desc_t* running = esp_app_get_description();
      LOG_INF("OTA", "Image: project %s, version %s", incoming.project_name, incoming.version);
      // The project name comes from the folder the firmware was built in:
      // release builds say "maatje-sticky", a local build says whatever its
      // checkout is called. Accept a release, or the same build as running.
      const bool release = std::strncmp(incoming.project_name, kReleaseProject, sizeof(incoming.project_name)) == 0;
      const bool same = std::strncmp(incoming.project_name, running->project_name, sizeof(incoming.project_name)) == 0;
      if (!release && !same) {
        LOG_ERR("OTA", "Image is project %s, running %s", incoming.project_name, running->project_name);
        error = "not a firmware for this device";
      }
    }
    const int total = esp_https_ota_get_image_size(handle);
    while (!*error) {
      err = esp_https_ota_perform(handle);
      if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) break;
      if (total > 0) {
        const int pct = static_cast<int>(static_cast<int64_t>(esp_https_ota_get_image_len_read(handle)) * 100 / total);
        Locked lock;
        g_status.percent = pct;
      }
    }
    if (!*error && err != ESP_OK) {
      LOG_ERR("OTA", "Download failed: %s", esp_err_to_name(err));
      error = "download failed";
    }
    if (!*error && !esp_https_ota_is_complete_data_received(handle)) error = "download incomplete";
    if (*error) {
      esp_https_ota_abort(handle);
    } else {
      // Validates the image and makes it the boot partition.
      err = esp_https_ota_finish(handle);
      if (err != ESP_OK) {
        LOG_ERR("OTA", "Image rejected: %s", esp_err_to_name(err));
        error = "image check failed";
      }
    }
  }
  if (*error) {
    setState(State::Failed, error);
  } else {
    LOG_INF("OTA", "Update installed; reboot to start it");
    Locked lock;
    g_status.percent = 100;
    g_status.state = State::Done;
  }
  g_busy = false;
  vTaskDelete(nullptr);
}

bool spawn(TaskFunction_t task, const char* name, const State state) {
  bool expected = false;
  if (!g_busy.compare_exchange_strong(expected, true)) return false;
  {
    Locked lock;
    g_status.state = state;
    g_status.percent = 0;
    g_status.error = "";
  }
  if (xTaskCreatePinnedToCore(task, name, kTaskStackBytes, nullptr, 1, nullptr, 0) != pdPASS) {
    setState(State::Failed, "out of memory");
    g_busy = false;
    return false;
  }
  return true;
}

}  // namespace

bool startCheck() { return spawn(&checkTask, "PetOtaCheck", State::Checking); }

bool startInstall() {
  {
    Locked lock;
    if (g_status.state != State::Available || g_firmwareUrl.empty()) return false;
  }
  return spawn(&installTask, "PetOtaInstall", State::Installing);
}

Status status() {
  Locked lock;
  return g_status;
}

bool busy() { return g_busy; }

}  // namespace petota

#else  // !MAATJE_PET: the reader builds update through OtaUpdater.

namespace petota {
bool startCheck() { return false; }
bool startInstall() { return false; }
Status status() { return Status{}; }
bool busy() { return false; }
}  // namespace petota

#endif  // MAATJE_PET
