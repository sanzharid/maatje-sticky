#pragma once

#include <WiFi.h>

#include <string>

class GfxRenderer;

namespace NetworkStartup {

// One snapshot per network lifecycle transition; no persistent buffers.
void logMemory(const char* stage);

// Preserve render memory when PSRAM/internal SRAM headroom is healthy; otherwise
// release it before the Wi-Fi driver starts allocating.
void prepare(GfxRenderer& renderer);

// The only entry point for enabling STA/AP mode in application code.
bool setMode(GfxRenderer& renderer, wifi_mode_t mode);

// Starts joining a network in station mode (already set with setMode), the
// way the Wi-Fi picker does: all channels are scanned and the strongest access
// point with that name wins, so homes with a mesh or a repeater work. Turns on
// automatic reconnects and logs why the station drops (reason codes).
void beginStation(const std::string& ssid, const std::string& password);

// Joins one of the saved networks (WifiCredentialStore): attempt 0 is the last
// one that worked, later attempts go through the others in turn, so a device
// that moves between home and elsewhere finds whichever is in range. Station
// mode must already be on. False when nothing is saved.
bool beginSavedNetwork(size_t attempt);

}  // namespace NetworkStartup
