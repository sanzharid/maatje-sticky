#include "GeminiJob.h"

#include <Logging.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <WiFi.h>
#include <lwip/sockets.h>

#include <atomic>
#include <cerrno>
#include <new>
#include <string>

#include "network/NetResolve.h"
#include "network/WifiPowerSaveGuard.h"

namespace applab {

namespace {

// mbedTLS handshakes need more stack than plain HTTP: verifying Google's
// certificate chain (RSA or ECDSA, depending on which server answers) runs deep.
// 12 KB crashed in the handshake on the Sticky, so give it 20 KB; the task logs
// its stack high-water mark after every request to keep the margin visible.
constexpr uint32_t kTaskStackBytes = 20 * 1024;
// A complete app is under 32 KiB of Lua; JSON escaping and thought parts add
// more, so allow generous headroom and stop beyond it.
constexpr size_t kMaxReplyBytes = 384 * 1024;
constexpr int kReadChunk = 2048;

// ESP-IDF's HTTP client over mbedTLS, not the SDK's wolfSSL client: it checks
// the server certificate against the built-in root bundle *and* the hostname,
// so the API key only ever reaches generativelanguage.googleapis.com.
std::string hostOf(const std::string& url) {
  size_t start = url.find("://");
  start = start == std::string::npos ? 0 : start + 3;
  const size_t end = url.find_first_of(":/", start);
  return url.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// --- one kept-alive connection ----------------------------------------------
//
// A TLS handshake with Google costs the ESP32 about a second (more over a phone
// hotspot), so the connection of the last request is kept open and the next
// request reuses it: a chat turn then pays only for the model. One request at a
// time owns it (a second concurrent one uses a fresh client of its own). It is
// dropped when it has been idle too long, when Wi-Fi drops, or when the server
// has closed it.
constexpr uint32_t kMaxIdleMs = 60 * 1000;

struct SharedConnection {
  esp_http_client_handle_t client = nullptr;
  std::string host;
  uint32_t lastUsedMs = 0;
  uint32_t wifiGeneration = 0;
};
SharedConnection shared;
std::atomic<bool> sharedBusy{false};
std::atomic<uint32_t> wifiGeneration{0};

void watchWifi() {
  static bool registered = false;
  if (registered) return;
  registered = true;
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) { wifiGeneration.fetch_add(1); },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

// True if the kept-alive socket is still open: no FIN and no stray bytes
// (a TLS close_notify) waiting on it.
bool socketLooksAlive(esp_http_client_handle_t client) {
  const int fd = esp_http_client_get_socket(client);
  if (fd < 0) return false;
  char probe;
  const int got = recv(fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
  return got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
}

void dropShared() {
  if (!shared.client) return;
  esp_http_client_close(shared.client);
  esp_http_client_cleanup(shared.client);
  shared.client = nullptr;
  shared.host.clear();
}

esp_http_client_handle_t newClient(const GeminiJob& job) {
  esp_http_client_config_t config = {};
  config.url = job.url.c_str();
  config.method = HTTP_METHOD_POST;
  config.timeout_ms = static_cast<int>(job.timeoutMs);
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.buffer_size = 4096;
  config.buffer_size_tx = 2048;
  config.disable_auto_redirect = true;
  config.keep_alive_enable = true;
  return esp_http_client_init(&config);
}

// Sends the request and reads the response headers; false if the connection
// failed at any point (the caller may retry on a fresh one).
bool sendRequest(esp_http_client_handle_t client, GeminiJob& job, esp_err_t& openErr) {
  openErr = esp_http_client_open(client, static_cast<int>(job.body.size()));
  if (openErr != ESP_OK) return false;
  size_t sent = 0;
  while (sent < job.body.size() && !job.cancel) {
    const int wrote = esp_http_client_write(client, job.body.data() + sent, static_cast<int>(job.body.size() - sent));
    if (wrote <= 0) break;
    sent += static_cast<size_t>(wrote);
  }
  if (sent != job.body.size()) return false;
  if (esp_http_client_fetch_headers(client) < 0) return false;
  job.httpStatus = esp_http_client_get_status_code(client);
  return job.httpStatus > 0;
}

void runRequest(GeminiJob& job) {
  // Modem sleep stalls TLS on some access points (phone hotspots buffer badly
  // for sleeping clients), so keep the radio awake for the whole exchange.
  WifiPowerSaveGuard psGuard;
  watchWifi();
  const uint32_t t0 = millis();
  const std::string host = hostOf(job.url);
  // A hotspot's DNS can fail while the link is up: fall back to public DNS.
  if (!netresolve::ensureResolvable(host.c_str())) {
    job.error = job.cancel ? GeminiJob::Error::Cancelled : GeminiJob::Error::NoDns;
    return;
  }

  // Take the shared connection if nobody else has it.
  bool expected = false;
  const bool useShared = sharedBusy.compare_exchange_strong(expected, true);
  esp_http_client_handle_t client = nullptr;
  bool reused = false;
  if (useShared) {
    const uint32_t now = millis();
    if (shared.client && (shared.host != host || now - shared.lastUsedMs > kMaxIdleMs ||
                          shared.wifiGeneration != wifiGeneration.load() || !socketLooksAlive(shared.client))) {
      dropShared();
    }
    if (shared.client) {
      client = shared.client;
      reused = true;
      esp_http_client_set_url(client, job.url.c_str());
      esp_http_client_set_timeout_ms(client, static_cast<int>(job.timeoutMs));
    } else {
      client = newClient(job);
      shared.client = client;
      shared.host = host;
    }
  } else {
    client = newClient(job);
  }
  auto finish = [&](const bool keep) {
    if (useShared) {
      if (keep) {
        shared.lastUsedMs = millis();
        shared.wifiGeneration = wifiGeneration.load();
      } else {
        dropShared();
      }
      sharedBusy.store(false);
    } else if (client) {
      esp_http_client_close(client);
      esp_http_client_cleanup(client);
    }
  };
  if (!client) {
    job.error = GeminiJob::Error::NoMemory;
    if (useShared) shared.client = nullptr;
    finish(false);
    return;
  }
  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_header(client, "x-goog-api-key", job.apiKey.c_str());

  esp_err_t openErr = ESP_OK;
  bool ok = sendRequest(client, job, openErr);
  if (!ok && !job.cancel) {
    if (reused) {
      // The kept connection had gone stale: reconnect right away.
      LOG_INF("APPLAB", "Kept connection was stale, reconnecting");
    } else {
      // One retry: the first TLS handshake over a cellular link often times out.
      LOG_ERR("APPLAB", "Gemini connect failed (%s), retrying", esp_err_to_name(openErr));
      netresolve::logStationInfo("APPLAB");
      delay(1000);
    }
    esp_http_client_close(client);
    reused = false;
    job.httpStatus = 0;
    ok = sendRequest(client, job, openErr);
  }
  const uint32_t tHeaders = millis();
  if (!ok) {
    LOG_ERR("APPLAB", "Gemini request failed (%s)", esp_err_to_name(openErr));
    job.error = job.cancel ? GeminiJob::Error::Cancelled : GeminiJob::Error::Unreachable;
    finish(false);
    return;
  }
  // The read buffer lives in PSRAM rather than on this task's stack, so the
  // handshake above has the whole stack.
  auto* chunk = static_cast<char*>(heap_caps_malloc(kReadChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!chunk) chunk = static_cast<char*>(malloc(kReadChunk));
  if (!chunk) {
    LOG_ERR("APPLAB", "OOM: Gemini read buffer");
    job.error = GeminiJob::Error::NoMemory;
    finish(false);
    return;
  }
  while (!job.cancel) {
    const int got = esp_http_client_read(client, chunk, kReadChunk);
    if (got < 0) {
      job.error = GeminiJob::Error::Unreachable;
      break;
    }
    if (got == 0) break;
    if (job.reply.size() + static_cast<size_t>(got) > kMaxReplyBytes) {
      job.error = GeminiJob::Error::TooLarge;
      break;
    }
    job.reply.append(chunk, static_cast<size_t>(got));
  }
  heap_caps_free(chunk);
  if (job.cancel) job.error = GeminiJob::Error::Cancelled;
  const bool keep = job.error == GeminiJob::Error::None && esp_http_client_is_complete_data_received(client);
  LOG_INF("APPLAB", "Gemini timing: %s, answer after %u ms, total %u ms", reused ? "reused connection" : "new connection",
          static_cast<unsigned>(tHeaders - t0), static_cast<unsigned>(millis() - t0));
  finish(keep);
}

void geminiTask(void* param) {
  auto* job = static_cast<GeminiJob*>(param);
  LOG_INF("APPLAB", "Gemini request start: internal free=%u largest=%u",
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  runRequest(*job);
  LOG_INF("APPLAB", "Gemini request done: http=%d err=%u bytes=%u stack left=%u", job->httpStatus,
          static_cast<unsigned>(job->error), static_cast<unsigned>(job->reply.size()),
          static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  job->state = job->error == GeminiJob::Error::None ? GeminiJob::State::Done : GeminiJob::State::Failed;
  job->release();
  vTaskDelete(nullptr);
}

}  // namespace

void dropGeminiConnection() {
  bool expected = false;
  if (!sharedBusy.compare_exchange_strong(expected, true)) return;
  if (shared.client) LOG_INF("APPLAB", "Closing the kept Gemini connection");
  dropShared();
  sharedBusy.store(false);
}

GeminiJob* GeminiJob::create() { return new (std::nothrow) GeminiJob(); }

void GeminiJob::release() {
  if (refs.fetch_sub(1) == 1) delete this;
}

bool startGeminiJob(GeminiJob* job) {
  job->refs.fetch_add(1);
  if (xTaskCreatePinnedToCore(&geminiTask, "AppLabNet", kTaskStackBytes, job, 1, nullptr, 0) != pdPASS) {
    job->refs.fetch_sub(1);
    LOG_ERR("APPLAB", "Failed to start the Gemini task");
    return false;
  }
  return true;
}

}  // namespace applab
