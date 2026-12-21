#pragma once

// Name resolution that survives networks with a broken or missing DNS server.
//
// Phone hotspots (an iPhone's in particular) hand out a DNS server that
// sometimes never answers small IoT clients, or none at all, while the link
// itself is fine: the device shows "connected" and every request then fails.
// ensureResolvable() looks the host up with the network's own DNS first and,
// if that fails, switches the station to public resolvers and tries again.
namespace netresolve {

// True when `host` resolves to an IPv4 address (after falling back to public
// DNS if needed). Blocks for up to a few seconds; call it from a worker task.
bool ensureResolvable(const char* host);

// Logs the station's IP, gateway, DNS servers and signal, for diagnosing a
// network that "connects but doesn't work".
void logStationInfo(const char* tag);

}  // namespace netresolve
