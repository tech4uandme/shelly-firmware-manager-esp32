#include "ble_inventory_codec.h"

#include <cstring>
#include <new>

namespace sfm {
namespace {

static constexpr uint8_t BLE_INVENTORY_SCHEMA_VERSION = 1;

bool readHex(JsonVariantConst value, char* target, size_t capacity,
             size_t byteCount) {
  if (!value.is<const char*>()) return false;
  const char* text = value.as<const char*>();
  const size_t length = text ? strlen(text) : 0;
  if (byteCount >= capacity || length != byteCount * 2) return false;
  for (size_t i = 0; i < length; ++i) {
    const char digit = text[i];
    if (!((digit >= '0' && digit <= '9') ||
          (digit >= 'A' && digit <= 'F') ||
          (digit >= 'a' && digit <= 'f'))) {
      return false;
    }
  }
  memcpy(target, text, length);
  target[length] = '\0';
  return true;
}

bool readRequiredBool(JsonVariantConst value, bool& target) {
  if (!value.is<bool>()) return false;
  target = value.as<bool>();
  return true;
}

bool readRequiredString(JsonVariantConst value, char* target, size_t capacity) {
  if (!value.is<const char*>()) return false;
  const char* text = value.as<const char*>();
  if (!text || !text[0]) return false;
  const size_t length = strlen(text);
  if (length >= capacity) return false;
  memcpy(target, text, length + 1);
  return true;
}

bool readHexByte(const char* hex, size_t index, uint8_t& value) {
  const auto nibble = [](char digit, uint8_t& result) {
    if (digit >= '0' && digit <= '9') {
      result = static_cast<uint8_t>(digit - '0');
      return true;
    }
    if (digit >= 'A' && digit <= 'F') {
      result = static_cast<uint8_t>(digit - 'A' + 10);
      return true;
    }
    if (digit >= 'a' && digit <= 'f') {
      result = static_cast<uint8_t>(digit - 'a' + 10);
      return true;
    }
    return false;
  };
  uint8_t high = 0;
  uint8_t low = 0;
  if (!nibble(hex[index * 2], high) || !nibble(hex[index * 2 + 1], low)) {
    return false;
  }
  value = static_cast<uint8_t>((high << 4) | low);
  return true;
}

bool readDevice(JsonVariantConst item, BleDeviceRecord& device) {
  if (!item.is<JsonObjectConst>() ||
      !readRequiredString(item["address"], device.address,
                          sizeof(device.address)) ||
      !item["rssi"].is<int>() ||
      !item["manufacturerDataBytes"].is<uint8_t>() ||
      !item["bthomeDataBytes"].is<uint8_t>() ||
      !item["sightings"].is<uint16_t>() ||
      !readRequiredBool(item["manufacturerDataTruncated"],
                        device.manufacturerDataTruncated) ||
      !readRequiredBool(item["bthomeDataTruncated"],
                        device.bthomeDataTruncated) ||
      !readRequiredBool(item["serviceUuidsTruncated"],
                        device.serviceUuidsTruncated)) {
    return false;
  }

  const int rssi = item["rssi"].as<int>();
  const size_t manufacturerBytes =
    item["manufacturerDataBytes"].as<uint8_t>();
  const size_t bthomeBytes = item["bthomeDataBytes"].as<uint8_t>();
  if (rssi < INT8_MIN || rssi > INT8_MAX ||
      manufacturerBytes > MAX_BLE_MANUFACTURER_DATA_BYTES ||
      bthomeBytes > MAX_BLE_BTHOME_DATA_BYTES) {
    return false;
  }
  device.rssi = static_cast<int8_t>(rssi);
  device.manufacturerDataBytes = static_cast<uint8_t>(manufacturerBytes);
  device.bthomeDataBytes = static_cast<uint8_t>(bthomeBytes);
  device.sightings = item["sightings"].as<uint16_t>();
  device.lastSeenMs = 0;
  if (!readHex(item["manufacturerDataHex"], device.manufacturerDataHex,
               sizeof(device.manufacturerDataHex), manufacturerBytes) ||
      !readHex(item["bthomeDataHex"], device.bthomeDataHex,
               sizeof(device.bthomeDataHex), bthomeBytes)) {
    return false;
  }

  JsonArrayConst uuids = item["serviceUuids"].as<JsonArrayConst>();
  if (!item["serviceUuids"].is<JsonArrayConst>() ||
      uuids.size() > MAX_BLE_SERVICE_UUIDS) {
    return false;
  }
  for (JsonVariantConst uuid : uuids) {
    if (!readRequiredString(uuid, device.serviceUuids[device.serviceUuidCount],
                            sizeof(device.serviceUuids[0]))) {
      return false;
    }
    ++device.serviceUuidCount;
  }

  if (bthomeBytes) {
    uint8_t data[MAX_BLE_BTHOME_DATA_BYTES] = {};
    for (size_t i = 0; i < bthomeBytes; ++i) {
      if (!readHexByte(device.bthomeDataHex, i, data[i])) return false;
    }
    device.bthome = decodeBTHomeV2(data, bthomeBytes,
                                   device.bthomeDataTruncated);
    device.rawOnly = device.bthome.status != BTHomeStatus::Decoded;
  }
  return true;
}

}  // namespace

bool decodeBleInventory(const char* json, size_t length,
                        BleInventorySnapshot& snapshot) {
  if (!json || !length) return false;
  JsonDocument document;
  if (deserializeJson(document, json, length,
                      DeserializationOption::NestingLimit(6)) ||
      !document.is<JsonObject>() ||
      !document["schemaVersion"].is<uint8_t>() ||
      document["schemaVersion"].as<uint8_t>() != BLE_INVENTORY_SCHEMA_VERSION ||
      !document["observations"].is<uint32_t>() ||
      !document["devices"].is<JsonArray>()) {
    return false;
  }

  JsonArrayConst devices = document["devices"].as<JsonArrayConst>();
  if (devices.size() > MAX_BLE_DEVICES) return false;
  BleInventorySnapshot* decoded =
    new (std::nothrow) BleInventorySnapshot();
  if (!decoded) return false;
  decoded->observations = document["observations"].as<uint32_t>();
  for (JsonVariantConst item : devices) {
    if (!readDevice(item, decoded->devices[decoded->deviceCount])) {
      delete decoded;
      return false;
    }
    ++decoded->deviceCount;
  }
  snapshot = *decoded;
  delete decoded;
  return true;
}

bool encodeBleInventory(const BleInventorySnapshot& snapshot,
                        JsonDocument& document) {
  if (snapshot.deviceCount > MAX_BLE_DEVICES) return false;
  document.clear();
  document["schemaVersion"] = BLE_INVENTORY_SCHEMA_VERSION;
  document["observations"] = snapshot.observations;
  JsonArray devices = document["devices"].to<JsonArray>();
  for (size_t i = 0; i < snapshot.deviceCount; ++i) {
    const BleDeviceRecord& source = snapshot.devices[i];
    if (!source.address[0] ||
        !memchr(source.address, '\0', sizeof(source.address)) ||
        source.manufacturerDataBytes > MAX_BLE_MANUFACTURER_DATA_BYTES ||
        source.bthomeDataBytes > MAX_BLE_BTHOME_DATA_BYTES ||
        source.serviceUuidCount > MAX_BLE_SERVICE_UUIDS) {
      return false;
    }
    JsonObject device = devices.add<JsonObject>();
    device["address"] = source.address;
    device["rssi"] = source.rssi;
    device["manufacturerDataHex"] = source.manufacturerDataHex;
    device["manufacturerDataBytes"] = source.manufacturerDataBytes;
    device["manufacturerDataTruncated"] = source.manufacturerDataTruncated;
    device["bthomeDataHex"] = source.bthomeDataHex;
    device["bthomeDataBytes"] = source.bthomeDataBytes;
    device["bthomeDataTruncated"] = source.bthomeDataTruncated;
    device["serviceUuidsTruncated"] = source.serviceUuidsTruncated;
    device["sightings"] = source.sightings;
    JsonArray uuids = device["serviceUuids"].to<JsonArray>();
    for (size_t uuid = 0; uuid < source.serviceUuidCount; ++uuid) {
      if (!source.serviceUuids[uuid][0] ||
          !memchr(source.serviceUuids[uuid], '\0',
                  sizeof(source.serviceUuids[uuid]))) {
        return false;
      }
      uuids.add(source.serviceUuids[uuid]);
    }
  }
  return true;
}

}  // namespace sfm
