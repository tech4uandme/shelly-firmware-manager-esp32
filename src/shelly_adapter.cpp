#include "shelly_adapter.h"

#include <cstring>

namespace sfm {
namespace {

bool readString(JsonVariantConst value, std::string& output, size_t maxLength = 64) {
  if (!value.is<const char*>()) return false;
  const char* text = value.as<const char*>();
  if (!text || !text[0] || std::strlen(text) > maxLength) return false;
  output = text;
  return true;
}

bool readOptionalString(JsonVariantConst value, std::string& output, size_t maxLength) {
  if (value.isUnbound()) return true;
  if (!value.is<const char*>()) return false;
  const char* text = value.as<const char*>();
  if (!text || std::strlen(text) > maxLength) return false;
  output = text;
  return true;
}

bool makeGen1StableIdFromMac(const std::string& mac, std::string& stableId) {
  std::string normalizedMac;
  normalizedMac.reserve(12);
  for (const char character : mac) {
    if (character == ':' || character == '-') continue;
    if (!((character >= '0' && character <= '9') ||
          (character >= 'a' && character <= 'f') ||
          (character >= 'A' && character <= 'F'))) {
      return false;
    }
    normalizedMac.push_back(
      character >= 'A' && character <= 'F' ? static_cast<char>(character - 'A' + 'a') : character);
  }
  if (normalizedMac.size() != 12) return false;
  stableId = "mac-" + normalizedMac;
  return true;
}

bool parseJsonObject(const char* payload, JsonDocument& doc, AdapterResult& result) {
  if (!payload || deserializeJson(doc, payload, DeserializationOption::NestingLimit(8)) ||
      !doc.is<JsonObject>()) {
    result.error = DeviceError::InvalidJson;
    return false;
  }
  if (!doc["error"].isUnbound()) {
    const int code = doc["error"]["code"] | 0;
    result.error = code == 401 || code == 403
      ? DeviceError::Authentication : DeviceError::Rpc;
    return false;
  }
  return true;
}

JsonVariantConst rpcResult(JsonDocument& doc) {
  JsonVariantConst result = doc["result"];
  return result.is<JsonObjectConst>() ? result : doc.as<JsonVariantConst>();
}

}  // namespace

AdapterCapabilities capabilities(Generation generation) {
  if (generation == Generation::Gen1) return {true, true, false};
  if (generation == Generation::Gen2Plus) return {true, true, true};
  return {false, false, false};
}

AdapterResult parseGen1DeviceInfo(const char* payload) {
  AdapterResult parsed;
  JsonDocument doc;
  if (!parseJsonObject(payload, doc, parsed)) return parsed;
  if (!readString(doc["type"], parsed.device.model) ||
      !readOptionalString(doc["mac"], parsed.device.mac, 32)) {
    parsed.error = DeviceError::MissingFields;
    return parsed;
  }
  const JsonVariantConst id = doc["id"];
  if (id.isUnbound()) {
    if (!makeGen1StableIdFromMac(parsed.device.mac, parsed.device.stableId)) {
      parsed.error = DeviceError::MissingFields;
      return parsed;
    }
  } else if (!readString(id, parsed.device.stableId)) {
    parsed.error = DeviceError::MissingFields;
    return parsed;
  }
  parsed.device.generation = Generation::Gen1;
  return parsed;
}

AdapterResult parseGen1OtaStatus(const char* payload) {
  AdapterResult parsed;
  JsonDocument doc;
  if (!parseJsonObject(payload, doc, parsed)) return parsed;
  if (!readString(doc["old_version"], parsed.device.firmware) ||
      !doc["has_update"].is<bool>() ||
      !readOptionalString(doc["new_version"], parsed.device.availableFirmware, 64)) {
    parsed.error = DeviceError::MissingFields;
    return parsed;
  }
  parsed.updateAvailable = doc["has_update"].as<bool>();
  if (parsed.updateAvailable && !readString(doc["new_version"], parsed.device.availableFirmware)) {
    parsed.error = DeviceError::MissingFields;
    return parsed;
  }
  if (parsed.updateAvailable) {
    parsed.device.stableAvailableFirmware = parsed.device.availableFirmware;
    parsed.device.availableChannel = "stable";
  }
  parsed.hasFirmwareStatus = true;
  return parsed;
}

AdapterResult parseGen2DeviceInfo(const char* payload) {
  AdapterResult parsed;
  JsonDocument doc;
  if (!parseJsonObject(payload, doc, parsed)) return parsed;
  const JsonVariantConst info = rpcResult(doc);
  if (!readString(info["id"], parsed.device.stableId)) {
    parsed.error = DeviceError::MissingFields;
    parsed.errorDetail = "id is missing, empty, or invalid";
    return parsed;
  }
  if (!readString(info["model"], parsed.device.model)) {
    parsed.error = DeviceError::MissingFields;
    parsed.errorDetail = "model is missing, empty, or invalid";
    return parsed;
  }
  if (!readString(info["ver"], parsed.device.firmware)) {
    parsed.error = DeviceError::MissingFields;
    parsed.errorDetail = "ver is missing, empty, or invalid";
    return parsed;
  }
  if (!readOptionalString(info["mac"], parsed.device.mac, 32)) {
    parsed.error = DeviceError::MissingFields;
    parsed.errorDetail = "mac is invalid";
    return parsed;
  }
  parsed.device.generation = Generation::Gen2Plus;
  const JsonVariantConst hardwareGeneration = info["gen"];
  if (hardwareGeneration.is<int>()) {
    switch (hardwareGeneration.as<int>()) {
      case 2:
        parsed.device.hardwareGeneration = HardwareGeneration::Gen2;
        break;
      case 3:
        parsed.device.hardwareGeneration = HardwareGeneration::Gen3;
        break;
      case 4:
        parsed.device.hardwareGeneration = HardwareGeneration::Gen4;
        break;
      default:
        break;
    }
  }
  return parsed;
}

AdapterResult parseGen2UpdateStatus(const char* payload) {
  AdapterResult parsed;
  if (payload) {
    const char* current = payload;
    while (*current == ' ' || *current == '\t' || *current == '\r' || *current == '\n') ++current;
    if (!*current) {
      parsed.hasFirmwareStatus = true;
      return parsed;
    }
  }
  JsonDocument doc;
  if (!parseJsonObject(payload, doc, parsed)) return parsed;
  const JsonVariantConst result = rpcResult(doc);
  const bool hasStable = !result["stable"].isUnbound();
  const bool hasBeta = !result["beta"].isUnbound();
  JsonVariantConst stable = result["stable"];
  JsonVariantConst beta = result["beta"];
  if (!hasStable && !hasBeta) {
    if (result.as<JsonObjectConst>().size() != 0) {
      parsed.error = DeviceError::MissingFields;
      parsed.errorDetail = "unexpected update-status fields";
      return parsed;
    }
    parsed.hasFirmwareStatus = true;
    return parsed;
  }
  if (hasStable) {
    if (!readString(stable["version"], parsed.device.stableAvailableFirmware)) {
      parsed.error = DeviceError::MissingFields;
      parsed.errorDetail = "stable.version is missing, empty, or invalid";
      return parsed;
    }
  }
  if (hasBeta) {
    if (!readString(beta["version"], parsed.device.betaAvailableFirmware)) {
      parsed.error = DeviceError::MissingFields;
      parsed.errorDetail = "beta.version is missing, empty, or invalid";
      return parsed;
    }
  }
  parsed.device.availableFirmware = !parsed.device.stableAvailableFirmware.empty()
    ? parsed.device.stableAvailableFirmware : parsed.device.betaAvailableFirmware;
  parsed.device.availableChannel = !parsed.device.stableAvailableFirmware.empty()
    ? "stable" : (parsed.device.betaAvailableFirmware.empty() ? "" : "beta");
  parsed.hasFirmwareStatus = true;
  parsed.updateAvailable = !parsed.device.stableAvailableFirmware.empty() ||
    !parsed.device.betaAvailableFirmware.empty();
  return parsed;
}

DeviceError parseGen2UpdateStartResponse(const char* payload) {
  if (!payload || !payload[0]) return DeviceError::None;
  JsonDocument doc;
  AdapterResult parsed;
  if (!parseJsonObject(payload, doc, parsed)) return parsed.error;
  const JsonVariantConst result = doc["result"];
  if (!result.isUnbound()) return DeviceError::None;
  const char* status = doc["status"] | static_cast<const char*>(nullptr);
  return status && std::strcmp(status, "updating") == 0
    ? DeviceError::None : DeviceError::MissingFields;
}

DeviceError classifyHttpFailure(int statusCode) {
  if (statusCode == HTTP_RESPONSE_BODY_REJECTED) return DeviceError::PayloadTooLarge;
  if (statusCode == -11) return DeviceError::Timeout;
  if (statusCode < 0) return DeviceError::Connection;
  if (statusCode == 401 || statusCode == 403) return DeviceError::Authentication;
  return DeviceError::Http;
}

const char* adapterErrorMessage(DeviceError error) {
  switch (error) {
    case DeviceError::Timeout: return "Timeout";
    case DeviceError::Http: return "HTTP error";
    case DeviceError::Connection: return "Connection error";
    case DeviceError::InvalidJson: return "Invalid JSON";
    case DeviceError::Rpc: return "Shelly RPC error";
    case DeviceError::MissingFields: return "Required fields are missing";
    case DeviceError::Authentication: return "Shelly authentication failed";
    case DeviceError::PayloadTooLarge: return "Response too large or incomplete";
    default: return "";
  }
}

}  // namespace sfm
