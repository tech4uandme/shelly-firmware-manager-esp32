#include "config.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <cstring>
#include <string>

#include "security_utils.h"
#include "logger.h"

namespace sfm {
namespace {

static constexpr char CONFIG_PATH[] = "/config.json";
static constexpr char CONFIG_TEMP_PATH[] = "/config.json.tmp";
static constexpr char CONFIG_BACKUP_PATH[] = "/config.json.bak";
static constexpr int CONFIG_VERSION = 1;
static constexpr size_t MAX_CONFIG_SIZE = 1024;
static constexpr size_t MAX_WIFI_SSID_LENGTH = 32;
static constexpr size_t MAX_WIFI_PASSWORD_LENGTH = 64;
static constexpr size_t MAX_IPV4_LENGTH = 15;
static constexpr size_t MAX_WEB_USERNAME_LENGTH = 32;
static constexpr size_t MIN_WEB_PASSWORD_LENGTH = 5;
static constexpr size_t MAX_WEB_PASSWORD_LENGTH = 64;

std::string wifiSsidValue;
std::string wifiPasswordValue;
std::string webUsernameValue;
std::string webPasswordValue;
std::string staticIpValue;
std::string gatewayValue;
std::string subnetMaskValue;
bool filesystemMounted = false;

bool validSubnetMask(const IPAddress& address) {
  const uint32_t mask = static_cast<uint32_t>(address[0]) << 24 |
    static_cast<uint32_t>(address[1]) << 16 |
    static_cast<uint32_t>(address[2]) << 8 |
    static_cast<uint32_t>(address[3]);
  const uint32_t inverted = ~mask;
  return mask && (inverted & (inverted + 1)) == 0;
}

bool validConfigValues(const char* wifiSsid, const char* wifiPassword,
                       const char* webUsername, const char* webPassword,
                       const char* staticIp, const char* gateway,
                       const char* subnetMask) {
  if (!isValidLabel(wifiSsid, MAX_WIFI_SSID_LENGTH) ||
      !wifiPassword || strlen(wifiPassword) > MAX_WIFI_PASSWORD_LENGTH ||
      !isValidLabel(webUsername, MAX_WEB_USERNAME_LENGTH) ||
      !isValidLabel(webPassword, MAX_WEB_PASSWORD_LENGTH)) {
    return false;
  }
  const size_t webPasswordLength = strlen(webPassword);
  if (webPasswordLength < MIN_WEB_PASSWORD_LENGTH ||
      !credentialsConfigured(webUsername, webPassword) ||
      !staticIp || !gateway || !subnetMask ||
      strlen(staticIp) > MAX_IPV4_LENGTH ||
      strlen(gateway) > MAX_IPV4_LENGTH ||
      strlen(subnetMask) > MAX_IPV4_LENGTH) {
    return false;
  }

  const bool hasStaticIp = staticIp[0];
  const bool hasGateway = gateway[0];
  const bool hasSubnetMask = subnetMask[0];
  if (!hasStaticIp && !hasGateway && !hasSubnetMask) return true;
  if (!hasStaticIp || !hasGateway || !hasSubnetMask) return false;

  IPAddress parsedStaticIp;
  IPAddress parsedGateway;
  IPAddress parsedSubnetMask;
  return parsedStaticIp.fromString(staticIp) &&
    parsedGateway.fromString(gateway) &&
    parsedSubnetMask.fromString(subnetMask) &&
    validSubnetMask(parsedSubnetMask);
}

bool mountFilesystem() {
  if (filesystemMounted) return true;
  if (!LittleFS.begin(true))
  { // true = formatOnFail
    Serial.println("LittleFS mount failed!");
    LittleFS.format();
    //LittleFS.begin();
  }

  filesystemMounted = LittleFS.begin(false);
  if (!filesystemMounted) {
    Logger::error("LittleFS mount failed; configuration storage unavailable");
  }
  return filesystemMounted;
}

bool readConfigString(JsonDocument& document, const char* key,
                      std::string& value, size_t maxLength, bool allowEmpty = false) {
  JsonVariantConst field = document[key];
  if (!field.is<const char*>()) return false;
  const char* text = field.as<const char*>();
  const size_t length = strlen(text);
  if (length > maxLength || (!allowEmpty && !length)) return false;
  value.assign(text, length);
  return true;
}

bool readOptionalConfigString(JsonDocument& document, const char* key,
                              std::string& value, size_t maxLength) {
  if (document[key].isNull()) {
    value.clear();
    return true;
  }
  return readConfigString(document, key, value, maxLength, true);
}

}  // namespace

bool Config::load() {
  if (!mountFilesystem()) return false;
  if (!LittleFS.exists(CONFIG_PATH) && LittleFS.exists(CONFIG_BACKUP_PATH)) {
    if (!LittleFS.rename(CONFIG_BACKUP_PATH, CONFIG_PATH)) {
      Logger::error("Unable to recover configuration backup");
      return false;
    }
  }
  if (!LittleFS.exists(CONFIG_PATH)) {
    Logger::warning("Configuration file is missing");
    return false;
  }

  File file = LittleFS.open(CONFIG_PATH, "r");
  if (!file) {
    Logger::error("Unable to open configuration file");
    return false;
  }
  const size_t length = file.size();
  if (!length || length > MAX_CONFIG_SIZE) {
    file.close();
    Logger::error("Configuration file has invalid size");
    return false;
  }
  JsonDocument document;
  const DeserializationError error = deserializeJson(document, file);
  file.close();
  if (error || !document["version"].is<int>() ||
      document["version"].as<int>() != CONFIG_VERSION) {
    Logger::error("Configuration file is invalid or has an unsupported version");
    return false;
  }

  std::string wifiSsid;
  std::string wifiPassword;
  std::string webUsername;
  std::string webPassword;
  std::string staticIp;
  std::string gateway;
  std::string subnetMask;
  if (!readConfigString(document, "wifiSsid", wifiSsid, MAX_WIFI_SSID_LENGTH) ||
      !readConfigString(document, "wifiPassword", wifiPassword,
                        MAX_WIFI_PASSWORD_LENGTH, true) ||
      !readConfigString(document, "webUsername", webUsername,
                        MAX_WEB_USERNAME_LENGTH) ||
      !readConfigString(document, "webPassword", webPassword,
                        MAX_WEB_PASSWORD_LENGTH) ||
      !readOptionalConfigString(document, "staticIp", staticIp, MAX_IPV4_LENGTH) ||
      !readOptionalConfigString(document, "gateway", gateway, MAX_IPV4_LENGTH) ||
      !readOptionalConfigString(document, "subnetMask", subnetMask,
                                MAX_IPV4_LENGTH) ||
      !validConfigValues(wifiSsid.c_str(), wifiPassword.c_str(),
                         webUsername.c_str(), webPassword.c_str(),
                         staticIp.c_str(), gateway.c_str(), subnetMask.c_str())) {
    Logger::error("Configuration fields are invalid");
    return false;
  }

  wifiSsidValue.swap(wifiSsid);
  wifiPasswordValue.swap(wifiPassword);
  webUsernameValue.swap(webUsername);
  webPasswordValue.swap(webPassword);
  staticIpValue.swap(staticIp);
  gatewayValue.swap(gateway);
  subnetMaskValue.swap(subnetMask);
  return true;
}

bool Config::save(const char* wifiSsid, const char* wifiPassword,
                  const char* webUsername, const char* webPassword,
                  const char* staticIp, const char* gateway,
                  const char* subnetMask) {
  if (!validConfigValues(wifiSsid, wifiPassword, webUsername, webPassword,
                         staticIp, gateway, subnetMask)) {
    Logger::warning("Rejected invalid configuration values");
    return false;
  }
  if (!mountFilesystem()) return false;

  JsonDocument document;
  document["version"] = CONFIG_VERSION;
  document["wifiSsid"] = wifiSsid;
  document["wifiPassword"] = wifiPassword;
  document["webUsername"] = webUsername;
  document["webPassword"] = webPassword;
  document["staticIp"] = staticIp;
  document["gateway"] = gateway;
  document["subnetMask"] = subnetMask;
  const size_t expected = measureJson(document);
  if (expected > MAX_CONFIG_SIZE) {
    Logger::error("Configuration exceeds maximum size");
    return false;
  }

  File file = LittleFS.open(CONFIG_TEMP_PATH, "w");
  if (!file) {
    Logger::error("Unable to open temporary configuration file");
    return false;
  }
  const size_t written = serializeJson(document, file);
  file.flush();
  file.close();
  if (written != expected) {
    LittleFS.remove(CONFIG_TEMP_PATH);
    Logger::error("Incomplete configuration write");
    return false;
  }

  const bool hadOriginal = LittleFS.exists(CONFIG_PATH);
  if (hadOriginal) {
    if (LittleFS.exists(CONFIG_BACKUP_PATH)) LittleFS.remove(CONFIG_BACKUP_PATH);
    if (!LittleFS.rename(CONFIG_PATH, CONFIG_BACKUP_PATH)) {
      LittleFS.remove(CONFIG_TEMP_PATH);
      Logger::error("Unable to back up configuration file");
      return false;
    }
  }
  if (!LittleFS.rename(CONFIG_TEMP_PATH, CONFIG_PATH)) {
    if (hadOriginal && !LittleFS.rename(CONFIG_BACKUP_PATH, CONFIG_PATH)) {
      Logger::error("Configuration replacement and backup recovery failed");
    }
    Logger::error("Unable to finalize configuration file");
    return false;
  }
  if (hadOriginal) LittleFS.remove(CONFIG_BACKUP_PATH);

  wifiSsidValue = wifiSsid;
  wifiPasswordValue = wifiPassword;
  webUsernameValue = webUsername;
  webPasswordValue = webPassword;
  staticIpValue = staticIp;
  gatewayValue = gateway;
  subnetMaskValue = subnetMask;
  return true;
}

bool Config::wifiConfigured() {
  return !wifiSsidValue.empty();
}

bool Config::webCredentialsConfigured() {
  return credentialsConfigured(webUsernameValue.c_str(), webPasswordValue.c_str());
}

const char* Config::wifiSsid() { return wifiSsidValue.c_str(); }
const char* Config::wifiPassword() { return wifiPasswordValue.c_str(); }
const char* Config::webUsername() { return webUsernameValue.c_str(); }
const char* Config::webPassword() { return webPasswordValue.c_str(); }
const char* Config::staticIp() { return staticIpValue.c_str(); }
const char* Config::gateway() { return gatewayValue.c_str(); }
const char* Config::subnetMask() { return subnetMaskValue.c_str(); }

bool WifiConnection::connect(uint32_t timeoutMs) {
  if (!Config::wifiConfigured()) return false;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);
  if (Config::staticIp()[0]) {
    IPAddress address;
    IPAddress gateway;
    IPAddress subnetMask;
    if (!address.fromString(Config::staticIp()) ||
        !gateway.fromString(Config::gateway()) ||
        !subnetMask.fromString(Config::subnetMask()) ||
        // Ohne explizites DNS wird bei statischer IP der DNS-Eintrag auf
        // 0.0.0.0 gesetzt. Dann können NTP und HTTPS keine Hostnamen auflösen.
        // Das Gateway ist im Normalfall auch der DNS-Server des Netzwerks.
        !WiFi.config(address, gateway, subnetMask, gateway)) {
      Logger::error("Unable to configure static WiFi address");
      return false;
    }
  }
  WiFi.begin(Config::wifiSsid(), Config::wifiPassword());
  const uint32_t startedAt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startedAt < timeoutMs) {
    delay(300);
  }
  if (WiFi.status() != WL_CONNECTED) {
    Logger::warning("WiFi connection failed");
    return false;
  }
  Logger::info("WiFi connected");
  return true;
}

}  // namespace sfm
