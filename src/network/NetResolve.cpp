#include "NetResolve.h"

#include <Logging.h>
#include <WiFi.h>
#include <esp_netif.h>
#include <lwip/netdb.h>

#include <cstring>

namespace netresolve {

namespace {

bool lookup(const char* host) {
  addrinfo hints = {};
  hints.ai_family = AF_INET;  // the hotspot may hand out AAAA answers we can't route
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* result = nullptr;
  const int err = getaddrinfo(host, nullptr, &hints, &result);
  if (result) freeaddrinfo(result);
  return err == 0 && result != nullptr;
}

void setDns(esp_netif_t* netif, esp_netif_dns_type_t type, const char* ip) {
  esp_netif_dns_info_t dns = {};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = esp_ip4addr_aton(ip);
  esp_netif_set_dns_info(netif, type, &dns);
}

}  // namespace

void logStationInfo(const char* tag) {
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (!netif) {
    LOG_INF(tag, "No station interface");
    return;
  }
  esp_netif_ip_info_t ip = {};
  esp_netif_get_ip_info(netif, &ip);
  esp_netif_dns_info_t main = {};
  esp_netif_dns_info_t backup = {};
  esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &main);
  esp_netif_get_dns_info(netif, ESP_NETIF_DNS_BACKUP, &backup);
  char ipText[16], gwText[16], dns1[16], dns2[16];
  esp_ip4addr_ntoa(&ip.ip, ipText, sizeof(ipText));
  esp_ip4addr_ntoa(&ip.gw, gwText, sizeof(gwText));
  esp_ip4addr_ntoa(&main.ip.u_addr.ip4, dns1, sizeof(dns1));
  esp_ip4addr_ntoa(&backup.ip.u_addr.ip4, dns2, sizeof(dns2));
  LOG_INF(tag, "Station ip=%s gw=%s dns=%s,%s rssi=%d ch=%d", ipText, gwText, dns1, dns2, WiFi.RSSI(), WiFi.channel());
}

bool ensureResolvable(const char* host) {
  if (lookup(host)) return true;
  LOG_ERR("NET", "DNS lookup of %s failed with the network's DNS", host);
  logStationInfo("NET");
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (!netif) return false;
  // Public resolvers: Cloudflare first, Google as the backup.
  setDns(netif, ESP_NETIF_DNS_MAIN, "1.1.1.1");
  setDns(netif, ESP_NETIF_DNS_BACKUP, "8.8.8.8");
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (lookup(host)) {
      LOG_INF("NET", "DNS works with public resolvers");
      return true;
    }
    delay(500);
  }
  LOG_ERR("NET", "DNS lookup of %s failed with public resolvers too", host);
  return false;
}

}  // namespace netresolve
