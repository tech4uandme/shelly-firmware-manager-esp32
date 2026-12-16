#pragma once

#include <cstdint>

namespace sfm {

class Config {
 public:
  static bool load();
  static bool save(const char* wifiSsid, const char* wifiPassword,
                   const char* webUsername, const char* webPassword,
                   const char* staticIp, const char* gateway,
                   const char* subnetMask);
  static bool wifiConfigured();
  static bool webCredentialsConfigured();
  static const char* wifiSsid();
  static const char* wifiPassword();
  static const char* webUsername();
  static const char* webPassword();
  static const char* staticIp();
  static const char* gateway();
  static const char* subnetMask();
};

class WifiConnection {
 public:
  bool connect(uint32_t timeoutMs);
};

}  // namespace sfm
