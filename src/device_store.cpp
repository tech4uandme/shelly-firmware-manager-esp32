#include "device_store.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#include "device_store_codec.h"
#include "logger.h"

namespace sfm {
namespace {

static constexpr size_t MAX_DEVICE_STORE_SIZE = 32768;

}  // namespace

bool DeviceStore::mount() {
  if (mounted_) return true;
  mounted_ = LittleFS.begin(false);
  if (!mounted_) Logger::error("LittleFS mount failed; device storage unavailable");
  return mounted_;
}

bool DeviceStore::load(std::vector<Device>& devices) {
  if (!mount()) return false;
  if (!LittleFS.exists("/devices.json") && LittleFS.exists("/devices.json.bak")) {
    if (!LittleFS.rename("/devices.json.bak", "/devices.json")) {
      Logger::error("Unable to recover device store backup");
      return false;
    }
  }
  if (!LittleFS.exists("/devices.json")) return true;
  File file = LittleFS.open("/devices.json", "r");
  if (!file) {
    Logger::error("Unable to open device store");
    return false;
  }
  const size_t length = file.size();
  if (!length || length > MAX_DEVICE_STORE_SIZE) {
    file.close();
    Logger::error("Device store has invalid size; preserving the file and disabling device storage");
    return false;
  }
  std::string json;
  json.resize(length);
  const size_t read = file.readBytes(&json[0], length);
  file.close();
  if (read != length) {
    Logger::error("Unable to read complete device store; preserving the file");
    return false;
  }
  StoreError error;
  std::string detail;
  std::vector<Device> decoded;
  if (!decodeDevices(json.c_str(), json.size(), decoded, error, &detail)) {
    const char* reason = "Device store rejected; preserving the file";
    switch (error) {
      case StoreError::InvalidJson:
        reason = "Device store has invalid JSON; preserving the file";
        break;
      case StoreError::UnsupportedVersion:
        reason = "Device store schema is unsupported; preserving the file";
        break;
      case StoreError::InvalidDocument:
        reason = "Device store document is invalid; preserving the file";
        break;
      case StoreError::TooManyDevices:
        reason = "Device store has too many devices; preserving the file";
        break;
      default:
        break;
    }
    Logger::error(reason);
    if (!detail.empty()) {
      Logger::error((std::string("Device store validation detail: ") + detail).c_str());
    }
    Logger::error("Rejected device store preserved; device storage is disabled");
    return false;
  }
  devices.swap(decoded);
  return true;
}

bool DeviceStore::save(const std::vector<Device>& devices) {
  if (!mount()) return false;
  JsonDocument document;
  if (!encodeDevices(devices, document)) return false;
  const size_t expected = measureJson(document);
  if (expected > MAX_DEVICE_STORE_SIZE) {
    Logger::error("Device store exceeds maximum size");
    return false;
  }
  const char* temporaryPath = "/devices.json.tmp";
  File file = LittleFS.open(temporaryPath, "w");
  if (!file) {
    Logger::error("Unable to open temporary device store");
    return false;
  }
  const size_t written = serializeJson(document, file);
  file.flush();
  file.close();
  if (written != expected) {
    LittleFS.remove(temporaryPath);
    Logger::error("Incomplete device store write");
    return false;
  }
  const bool hadOriginal = LittleFS.exists("/devices.json");
  if (hadOriginal) {
    if (LittleFS.exists("/devices.json.bak")) LittleFS.remove("/devices.json.bak");
    if (!LittleFS.rename("/devices.json", "/devices.json.bak")) {
      LittleFS.remove(temporaryPath);
      Logger::error("Unable to back up device store");
      return false;
    }
  }
  if (!LittleFS.rename(temporaryPath, "/devices.json")) {
    if (hadOriginal && !LittleFS.rename("/devices.json.bak", "/devices.json"))
      Logger::error("Device store replacement failed and backup recovery also failed");
    Logger::error("Unable to finalize device store");
    return false;
  }
  if (hadOriginal) LittleFS.remove("/devices.json.bak");
  return true;
}

}  // namespace sfm
