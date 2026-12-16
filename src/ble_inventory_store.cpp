#include "ble_inventory_store.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#include <string>

#include "ble_inventory_codec.h"
#include "logger.h"

namespace sfm {
namespace {

static constexpr size_t MAX_BLE_STORE_SIZE = 16384;
static constexpr char STORE_PATH[] = "/ble-devices.json";
static constexpr char BACKUP_PATH[] = "/ble-devices.json.bak";
static constexpr char TEMP_PATH[] = "/ble-devices.json.tmp";

}  // namespace

bool BleInventoryStore::mount() {
  if (mounted_) return true;
  mounted_ = LittleFS.begin(false);
  if (!mounted_) Logger::error("LittleFS mount failed; BLE inventory unavailable");
  return mounted_;
}

bool BleInventoryStore::load(BleInventorySnapshot& snapshot) {
  if (!mount()) return false;
  if (!LittleFS.exists(STORE_PATH) && LittleFS.exists(BACKUP_PATH)) {
    if (!LittleFS.rename(BACKUP_PATH, STORE_PATH)) {
      Logger::error("Unable to recover BLE inventory backup");
      return false;
    }
  }
  if (!LittleFS.exists(STORE_PATH)) return true;

  File file = LittleFS.open(STORE_PATH, "r");
  if (!file) {
    Logger::error("Unable to open BLE inventory");
    return false;
  }
  const size_t length = file.size();
  if (!length || length > MAX_BLE_STORE_SIZE) {
    file.close();
    Logger::error("BLE inventory has invalid size; preserving the file");
    return false;
  }
  std::string json(length, '\0');
  const size_t read = file.readBytes(&json[0], length);
  file.close();
  if (read != length) {
    Logger::error("Unable to read complete BLE inventory; preserving the file");
    return false;
  }

  if (!decodeBleInventory(json.c_str(), json.size(), snapshot)) {
    Logger::error("BLE inventory is invalid; preserving the file");
    return false;
  }
  return true;
}

bool BleInventoryStore::save(const BleInventorySnapshot& snapshot) {
  if (!mount()) return false;
  JsonDocument document;
  if (!encodeBleInventory(snapshot, document)) {
    Logger::error("Unable to encode BLE inventory");
    return false;
  }
  const size_t expected = measureJson(document);
  if (expected > MAX_BLE_STORE_SIZE) {
    Logger::error("BLE inventory exceeds maximum size");
    return false;
  }
  File file = LittleFS.open(TEMP_PATH, "w");
  if (!file) {
    Logger::error("Unable to open temporary BLE inventory");
    return false;
  }
  const size_t written = serializeJson(document, file);
  file.flush();
  file.close();
  if (written != expected) {
    LittleFS.remove(TEMP_PATH);
    Logger::error("Incomplete BLE inventory write");
    return false;
  }

  const bool hadOriginal = LittleFS.exists(STORE_PATH);
  if (hadOriginal) {
    if (LittleFS.exists(BACKUP_PATH)) LittleFS.remove(BACKUP_PATH);
    if (!LittleFS.rename(STORE_PATH, BACKUP_PATH)) {
      LittleFS.remove(TEMP_PATH);
      Logger::error("Unable to back up BLE inventory");
      return false;
    }
  }
  if (!LittleFS.rename(TEMP_PATH, STORE_PATH)) {
    if (hadOriginal && !LittleFS.rename(BACKUP_PATH, STORE_PATH)) {
      Logger::error("BLE inventory replacement failed and backup recovery also failed");
    }
    Logger::error("Unable to finalize BLE inventory");
    return false;
  }
  if (hadOriginal) LittleFS.remove(BACKUP_PATH);
  return true;
}

}  // namespace sfm
