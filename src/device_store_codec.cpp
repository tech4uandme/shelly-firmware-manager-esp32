#include "device_store_codec.h"

#include "security_utils.h"

namespace sfm {
namespace {

bool readOptionalString(JsonVariantConst value, std::string& target,
                        const char* field, size_t deviceIndex, std::string* detail) {
  if (value.isUnbound()) return true;
  if (!value.is<const char*>()) {
    if (detail) {
      *detail = "device[" + std::to_string(deviceIndex) + "]." + field +
        " must be a string";
    }
    return false;
  }
  const char* stringValue = value.as<const char*>();
  target = stringValue ? stringValue : "";
  return true;
}

}  // namespace

bool decodeDevices(const char* json, size_t length, std::vector<Device>& devices,
                   StoreError& error, std::string* detail) {
  error = StoreError::None;
  if (detail) detail->clear();
  if (!json || !length) {
    error = StoreError::InvalidJson;
    if (detail) *detail = "empty input";
    return false;
  }
  JsonDocument document;
  const DeserializationError parseError =
    deserializeJson(document, json, length, DeserializationOption::NestingLimit(8));
  if (parseError) {
    error = StoreError::InvalidJson;
    if (detail) *detail = parseError.c_str();
    return false;
  }
  if (!document.is<JsonObject>() || !document["devices"].is<JsonArray>()) {
    error = StoreError::InvalidDocument;
    if (detail) *detail = "expected an object with a devices array";
    return false;
  }
  JsonVariantConst versionValue = document["schemaVersion"];
  if (!versionValue.isUnbound() && !versionValue.is<uint8_t>()) {
    error = StoreError::InvalidDocument;
    if (detail) *detail = "schemaVersion must be an unsigned 8-bit integer";
    return false;
  }
  const uint8_t version = versionValue | 0;
  if (version > DEVICE_SCHEMA_VERSION) {
    error = StoreError::UnsupportedVersion;
    if (detail) *detail = "schemaVersion is newer than this firmware supports";
    return false;
  }
  JsonArrayConst array = document["devices"].as<JsonArrayConst>();
  if (array.size() > MAX_STORED_DEVICES) {
    error = StoreError::TooManyDevices;
    if (detail) *detail = "device count exceeds the configured limit";
    return false;
  }

  std::vector<Device> decoded;
  decoded.reserve(array.size());
  size_t deviceIndex = 0;
  for (JsonVariantConst item : array) {
    if (!item.is<JsonObjectConst>()) {
      error = StoreError::InvalidDocument;
      if (detail) *detail = "device entry is not an object";
      return false;
    }
    Device device;
    if (!readOptionalString(item["id"], device.stableId, "id", deviceIndex, detail) ||
        !readOptionalString(item["mac"], device.mac, "mac", deviceIndex, detail) ||
        !readOptionalString(item["ip"], device.ip, "ip", deviceIndex, detail) ||
        !readOptionalString(item["label"], device.label, "label", deviceIndex, detail) ||
        !readOptionalString(item["model"], device.model, "model", deviceIndex, detail) ||
        !readOptionalString(item["firmware"], device.firmware, "firmware", deviceIndex, detail) ||
        !readOptionalString(item["available"], device.availableFirmware, "available",
                            deviceIndex, detail) ||
        !readOptionalString(item["availableStable"], device.stableAvailableFirmware,
                            "availableStable", deviceIndex, detail) ||
        !readOptionalString(item["availableBeta"], device.betaAvailableFirmware,
                            "availableBeta", deviceIndex, detail) ||
        !readOptionalString(item["availableChannel"], device.availableChannel,
                            "availableChannel", deviceIndex, detail) ||
        !readOptionalString(item["lastError"], device.lastErrorMessage,
                            "lastError", deviceIndex, detail)) {
      error = StoreError::InvalidDocument;
      return false;
    }
    if (device.ip.empty() || !isValidIpv4(device.ip.c_str())) {
      error = StoreError::InvalidDocument;
      if (detail) *detail = "device[" + std::to_string(deviceIndex) + "].ip is invalid";
      return false;
    }
    const char* timestampFields[] = {"lastSeenMs", "lastCheckMs", "lastUpdatedMs"};
    for (const char* field : timestampFields) {
      JsonVariantConst value = item[field];
      if (!value.isUnbound() && !value.is<uint32_t>()) {
        error = StoreError::InvalidDocument;
        if (detail) {
          *detail = "device[" + std::to_string(deviceIndex) + "]." + field +
            " must be an unsigned 32-bit integer";
        }
        return false;
      }
    }
    device.lastSeenMs = item["lastSeenMs"] | 0U;
    device.lastCheckMs = item["lastCheckMs"] | 0U;
    device.lastUpdatedMs = item["lastUpdatedMs"] | 0U;
    const char* enumFields[] = {
      "generation", "hardwareGeneration", "state", "reachability", "lastErrorCode"
    };
    for (const char* field : enumFields) {
      JsonVariantConst value = item[field];
      if (!value.isUnbound() && !value.is<const char*>()) {
        error = StoreError::InvalidDocument;
        if (detail) {
          *detail = "device[" + std::to_string(deviceIndex) + "]." + field +
            " must be a string";
        }
        return false;
      }
    }
    const char* errorCode = item["lastErrorCode"] | "none";
    if (!parseDeviceError(errorCode, device.lastError)) {
      error = StoreError::InvalidDocument;
      if (detail) *detail = "device[" + std::to_string(deviceIndex) + "].lastErrorCode is unknown";
      return false;
    }
    const char* generation = item["generation"] | "auto";
    if (!parseGeneration(generation, device.generation)) {
      error = StoreError::InvalidDocument;
      if (detail) {
        *detail = "device[" + std::to_string(deviceIndex) +
          "].generation is unknown: " + generation;
      }
      return false;
    }
    const char* hardwareGeneration = item["hardwareGeneration"] | "unknown";
    if (!parseHardwareGeneration(hardwareGeneration, device.hardwareGeneration)) {
      error = StoreError::InvalidDocument;
      if (detail) {
        *detail = "device[" + std::to_string(deviceIndex) +
          "].hardwareGeneration is unknown: " + hardwareGeneration;
      }
      return false;
    }
    const char* state = item["state"] | "unknown";
    if (std::string(state) == "online" || std::string(state) == "current") {
      device.reachability = Reachability::Online;
      device.firmwareStatus = FirmwareStatus::Current;
    } else if (std::string(state) == "update_available") {
      device.reachability = Reachability::Online;
      device.firmwareStatus = FirmwareStatus::UpdateAvailable;
    } else if (std::string(state) == "offline") {
      device.reachability = Reachability::Offline;
    } else if (std::string(state) == "updating") {
      device.reachability = Reachability::Online;
      device.firmwareStatus = FirmwareStatus::Updating;
    } else if (std::string(state) == "checking") {
      device.firmwareStatus = FirmwareStatus::Checking;
    } else if (std::string(state) == "error") {
      device.firmwareStatus = FirmwareStatus::Error;
    } else if (std::string(state) != "unknown") {
      error = StoreError::InvalidDocument;
      if (detail) {
        *detail = "device[" + std::to_string(deviceIndex) +
          "].state is unknown: " + state;
      }
      return false;
    }
    if (!item["reachability"].isUnbound() &&
        !parseReachability(item["reachability"] | "", device.reachability)) {
      error = StoreError::InvalidDocument;
      if (detail) {
        *detail = "device[" + std::to_string(deviceIndex) +
          "].reachability is unknown";
      }
      return false;
    }
    decoded.push_back(device);
    ++deviceIndex;
  }
  devices.swap(decoded);
  return true;
}

bool encodeDevices(const std::vector<Device>& devices, JsonDocument& document) {
  if (devices.size() > MAX_STORED_DEVICES) return false;
  document.clear();
  document["schemaVersion"] = DEVICE_SCHEMA_VERSION;
  JsonArray array = document["devices"].to<JsonArray>();
  for (const Device& device : devices) {
    JsonObject item = array.add<JsonObject>();
    item["id"] = device.stableId;
    item["mac"] = device.mac;
    item["ip"] = device.ip;
    item["label"] = device.label;
    item["generation"] = generationName(device.generation);
    item["hardwareGeneration"] = hardwareGenerationName(device.hardwareGeneration);
    item["reachability"] = reachabilityName(device.reachability);
    item["model"] = device.model;
    item["firmware"] = device.firmware;
    item["available"] = device.availableFirmware;
    item["availableStable"] = device.stableAvailableFirmware;
    item["availableBeta"] = device.betaAvailableFirmware;
    item["availableChannel"] = device.availableChannel;
    item["state"] = deviceStateName(device);
    item["lastError"] = device.lastErrorMessage;
    item["lastErrorCode"] = deviceErrorName(device.lastError);
    item["lastSeenMs"] = device.lastSeenMs;
    item["lastCheckMs"] = device.lastCheckMs;
    item["lastUpdatedMs"] = device.lastUpdatedMs;
  }
  return true;
}

}  // namespace sfm
