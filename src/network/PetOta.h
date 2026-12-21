#pragma once

#include <cstdint>
#include <string>

// Over-the-air updates for the pet firmware, from this project's GitHub
// Releases (PET_OTA_REPO, set in platformio.ini).
//
// Unlike the reader's updater (OtaUpdater, insecure wolfSSL fetch through the
// CrossMux web proxy), both the release lookup and the download go through
// ESP-IDF's HTTP client with the built-in root certificate bundle: the server
// certificate and host name are checked, so only GitHub can supply the image.
// esp_https_ota then writes it to the idle OTA slot and validates it before it
// becomes bootable; a failed download leaves the running firmware untouched.
//
// Both steps run on a worker task; the UI polls status(). Wi-Fi must already be
// connected.
namespace petota {

enum class State : uint8_t { Idle, Checking, UpToDate, Available, Installing, Done, Failed };

struct Status {
  State state = State::Idle;
  int percent = 0;          // while Installing
  std::string latest;       // the newest release's tag, once checked
  const char* error = "";   // short English reason, for the log and the parent screen
};

// Looks up the latest release. No-op while a step is running.
bool startCheck();
// Downloads and installs the release found by startCheck(). Reboot afterwards.
bool startInstall();
Status status();
bool busy();

}  // namespace petota
