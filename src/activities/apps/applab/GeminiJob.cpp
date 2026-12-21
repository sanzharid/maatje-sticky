#include "GeminiJob.h"

#include <Logging.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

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

void runRequest(GeminiJob& job) {
  // Modem sleep stalls TLS on some access points (phone hotspots buffer badly
  // for sleeping clients), so keep the radio awake for the whole exchange.
  WifiPowerSaveGuard psGuard;
  // A hotspot's DNS can fail while the link is up: fall back to public DNS.
  if (!netresolve::ensureResolvable(hostOf(job.url).c_str())) {
    job.error = job.cancel ? GeminiJob::Error::Cancelled : GeminiJob::Error::NoDns;
    return;
  }

  esp_http_client_config_t config = {};
  config.url = job.url.c_str();
  config.method = HTTP_METHOD_POST;
  config.timeout_ms = static_cast<int>(job.timeoutMs);
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.buffer_size = 4096;
  config.buffer_size_tx = 2048;
  config.disable_auto_redirect = true;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client) {
    job.error = GeminiJob::Error::NoMemory;
    return;
  }
  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_header(client, "x-goog-api-key", job.apiKey.c_str());

  esp_err_t openErr = esp_http_client_open(client, static_cast<int>(job.body.size()));
  if (openErr != ESP_OK && !job.cancel) {
    // One retry: the first TLS handshake over a cellular link often times out.
    LOG_ERR("APPLAB", "Gemini connect failed (%s), retrying", esp_err_to_name(openErr));
    netresolve::logStationInfo("APPLAB");
    delay(1000);
    openErr = esp_http_client_open(client, static_cast<int>(job.body.size()));
  }
  if (openErr != ESP_OK) {
    LOG_ERR("APPLAB", "Gemini connect failed (%s)", esp_err_to_name(openErr));
    job.error = job.cancel ? GeminiJob::Error::Cancelled : GeminiJob::Error::Unreachable;
    esp_http_client_cleanup(client);
    return;
  }
  size_t sent = 0;
  while (sent < job.body.size() && !job.cancel) {
    const int wrote = esp_http_client_write(client, job.body.data() + sent, static_cast<int>(job.body.size() - sent));
    if (wrote <= 0) break;
    sent += static_cast<size_t>(wrote);
  }
  if (sent != job.body.size()) {
    job.error = job.cancel ? GeminiJob::Error::Cancelled : GeminiJob::Error::Unreachable;
    esp_http_client_cleanup(client);
    return;
  }

  esp_http_client_fetch_headers(client);
  job.httpStatus = esp_http_client_get_status_code(client);
  // The read buffer lives in PSRAM rather than on this task's stack, so the
  // handshake above has the whole stack.
  auto* chunk = static_cast<char*>(heap_caps_malloc(kReadChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!chunk) chunk = static_cast<char*>(malloc(kReadChunk));
  if (!chunk) {
    LOG_ERR("APPLAB", "OOM: Gemini read buffer");
    job.error = GeminiJob::Error::NoMemory;
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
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
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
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
