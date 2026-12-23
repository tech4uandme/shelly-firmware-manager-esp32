#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace sfm {

static constexpr size_t MAX_MANAGED_DEVICES = 50;

enum class Generation : uint8_t {
  Auto,
  Gen1,
  Gen2Plus
};

enum class HardwareGeneration : uint8_t {
  Unknown,
  Gen2,
  Gen3,
  Gen4
};

enum class Reachability : uint8_t {
  Unknown,
  Online,
  Offline
};

enum class FirmwareStatus : uint8_t {
  Unknown,
  Current,
  UpdateAvailable,
  Checking,
  Updating,
  Error
};

enum class DeviceError : uint8_t {
  None,
  Timeout,
  Http,
  Connection,
  InvalidJson,
  Rpc,
  MissingFields,
  Authentication,
  PayloadTooLarge
};

struct Device {
  std::string stableId;
  std::string mac;
  std::string ip;
  std::string label;
  Generation generation = Generation::Auto;
  HardwareGeneration hardwareGeneration = HardwareGeneration::Unknown;
  std::string model;
  std::string firmware;
  std::string availableFirmware;
  std::string stableAvailableFirmware;
  std::string betaAvailableFirmware;
  std::string availableChannel;
  Reachability reachability = Reachability::Unknown;
  FirmwareStatus firmwareStatus = FirmwareStatus::Unknown;
  DeviceError lastError = DeviceError::None;
  std::string lastErrorMessage;
  uint32_t lastSeenMs = 0;
  uint32_t lastCheckMs = 0;
  uint32_t lastUpdatedMs = 0;
};

inline const char* generationName(Generation generation) {
  switch (generation) {
    case Generation::Gen1: return "gen1";
    case Generation::Gen2Plus: return "gen2+";
    default: return "auto";
  }
}

inline bool parseGeneration(const char* value, Generation& generation) {
  if (!value || !value[0] || std::string(value) == "auto") {
    generation = Generation::Auto;
    return true;
  }
  if (std::string(value) == "gen1") {
    generation = Generation::Gen1;
    return true;
  }
  if (std::string(value) == "gen2+" || std::string(value) == "gen2plus") {
    generation = Generation::Gen2Plus;
    return true;
  }
  return false;
}

inline const char* hardwareGenerationName(HardwareGeneration generation) {
  switch (generation) {
    case HardwareGeneration::Gen2: return "gen2";
    case HardwareGeneration::Gen3: return "gen3";
    case HardwareGeneration::Gen4: return "gen4";
    default: return "unknown";
  }
}

inline bool parseHardwareGeneration(const char* value,
                                    HardwareGeneration& generation) {
  if (!value || !value[0] || std::string(value) == "unknown") {
    generation = HardwareGeneration::Unknown;
    return true;
  }
  if (std::string(value) == "gen2") {
    generation = HardwareGeneration::Gen2;
    return true;
  }
  if (std::string(value) == "gen3") {
    generation = HardwareGeneration::Gen3;
    return true;
  }
  if (std::string(value) == "gen4") {
    generation = HardwareGeneration::Gen4;
    return true;
  }
  return false;
}

inline const char* reachabilityName(Reachability value) {
  switch (value) {
    case Reachability::Online: return "online";
    case Reachability::Offline: return "offline";
    default: return "unknown";
  }
}

inline bool parseReachability(const char* value, Reachability& reachability) {
  if (!value || !value[0] || std::string(value) == "unknown")
    reachability = Reachability::Unknown;
  else if (std::string(value) == "online") reachability = Reachability::Online;
  else if (std::string(value) == "offline") reachability = Reachability::Offline;
  else return false;
  return true;
}

inline const char* firmwareStatusName(FirmwareStatus value) {
  switch (value) {
    case FirmwareStatus::Current: return "current";
    case FirmwareStatus::UpdateAvailable: return "update_available";
    case FirmwareStatus::Checking: return "checking";
    case FirmwareStatus::Updating: return "updating";
    case FirmwareStatus::Error: return "error";
    default: return "unknown";
  }
}

inline const char* deviceStateName(const Device& device) {
  if (device.firmwareStatus == FirmwareStatus::Updating) return "updating";
  if (device.firmwareStatus == FirmwareStatus::Error) return "error";
  if (device.reachability == Reachability::Offline) return "offline";
  return firmwareStatusName(device.firmwareStatus);
}

inline const char* deviceErrorName(DeviceError value) {
  switch (value) {
    case DeviceError::Timeout: return "timeout";
    case DeviceError::Http: return "http_error";
    case DeviceError::Connection: return "connection_error";
    case DeviceError::InvalidJson: return "invalid_json";
    case DeviceError::Rpc: return "rpc_error";
    case DeviceError::MissingFields: return "missing_fields";
    case DeviceError::Authentication: return "authentication_error";
    case DeviceError::PayloadTooLarge: return "payload_too_large";
    default: return "none";
  }
}

inline bool parseDeviceError(const char* value, DeviceError& error) {
  if (!value || !value[0] || std::string(value) == "none") {
    error = DeviceError::None;
    return true;
  }
  if (std::string(value) == "timeout") error = DeviceError::Timeout;
  else if (std::string(value) == "http_error") error = DeviceError::Http;
  else if (std::string(value) == "connection_error") error = DeviceError::Connection;
  else if (std::string(value) == "invalid_json") error = DeviceError::InvalidJson;
  else if (std::string(value) == "rpc_error") error = DeviceError::Rpc;
  else if (std::string(value) == "missing_fields") error = DeviceError::MissingFields;
  else if (std::string(value) == "authentication_error") error = DeviceError::Authentication;
  else if (std::string(value) == "payload_too_large") error = DeviceError::PayloadTooLarge;
  else return false;
  return true;
}

}  // namespace sfm
