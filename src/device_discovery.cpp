#include "device_discovery.h"

#include "security_utils.h"

namespace sfm {
namespace {

char uppercaseAscii(char value) {
  if (value >= 'a' && value <= 'z') return static_cast<char>(value - ('a' - 'A'));
  return value;
}

bool sameMac(const std::string& left, const std::string& right) {
  if (left.empty() || right.empty() || left.size() != right.size()) return false;
  for (size_t i = 0; i < left.size(); ++i) {
    if (uppercaseAscii(left[i]) != uppercaseAscii(right[i])) return false;
  }
  return true;
}

int findByStableId(const std::vector<Device>& devices, const std::string& stableId) {
  if (stableId.empty()) return -1;
  for (size_t i = 0; i < devices.size(); ++i) {
    if (devices[i].stableId == stableId) return static_cast<int>(i);
  }
  return -1;
}

int findByMac(const std::vector<Device>& devices, const std::string& mac) {
  if (mac.empty()) return -1;
  for (size_t i = 0; i < devices.size(); ++i) {
    if (sameMac(devices[i].mac, mac)) return static_cast<int>(i);
  }
  return -1;
}

int findByIp(const std::vector<Device>& devices, const std::string& ip) {
  for (size_t i = 0; i < devices.size(); ++i) {
    if (devices[i].ip == ip) return static_cast<int>(i);
  }
  return -1;
}

void mergeKnownFields(Device& target, const Device& source) {
  if (target.stableId.empty()) target.stableId = source.stableId;
  if (target.mac.empty()) target.mac = source.mac;
  if (target.label.empty()) target.label = source.label;
  if (target.model.empty()) target.model = source.model;
  if (target.firmware.empty()) target.firmware = source.firmware;
  if (target.availableFirmware.empty()) target.availableFirmware = source.availableFirmware;
  if (target.stableAvailableFirmware.empty()) {
    target.stableAvailableFirmware = source.stableAvailableFirmware;
  }
  if (target.betaAvailableFirmware.empty()) {
    target.betaAvailableFirmware = source.betaAvailableFirmware;
  }
  if (target.availableChannel.empty()) target.availableChannel = source.availableChannel;
  if (target.generation == Generation::Auto) target.generation = source.generation;
  if (target.hardwareGeneration == HardwareGeneration::Unknown) {
    target.hardwareGeneration = source.hardwareGeneration;
  }
  if (!target.lastSeenMs) target.lastSeenMs = source.lastSeenMs;
  if (!target.lastUpdatedMs) target.lastUpdatedMs = source.lastUpdatedMs;
  if (target.firmwareStatus == FirmwareStatus::Unknown) {
    target.firmwareStatus = source.firmwareStatus;
  }
}

void applyDiscovery(Device& target, const Device& discovered) {
  target.stableId = discovered.stableId.empty() ? target.stableId : discovered.stableId;
  target.mac = discovered.mac.empty() ? target.mac : discovered.mac;
  target.ip = discovered.ip;
  target.generation = discovered.generation;
  if (discovered.hardwareGeneration != HardwareGeneration::Unknown) {
    target.hardwareGeneration = discovered.hardwareGeneration;
  }
  if (!discovered.model.empty()) target.model = discovered.model;
  if (!discovered.firmware.empty()) target.firmware = discovered.firmware;
  if (!discovered.availableFirmware.empty()) {
    target.availableFirmware = discovered.availableFirmware;
  }
  if (!discovered.stableAvailableFirmware.empty()) {
    target.stableAvailableFirmware = discovered.stableAvailableFirmware;
  }
  if (!discovered.betaAvailableFirmware.empty()) {
    target.betaAvailableFirmware = discovered.betaAvailableFirmware;
  }
  if (!discovered.availableChannel.empty()) target.availableChannel = discovered.availableChannel;
  if (target.label.empty()) {
    target.label = discovered.label.empty() ? discovered.ip : discovered.label;
  }
  target.reachability = Reachability::Online;
  target.lastSeenMs = discovered.lastSeenMs;
  target.lastError = DeviceError::None;
  target.lastErrorMessage.clear();
}

}  // namespace

bool upsertDiscoveredDevice(std::vector<Device>& devices,
                            const Device& discovered,
                            size_t& index) {
  if (!isValidIpv4(discovered.ip.c_str()) ||
      (discovered.stableId.empty() && discovered.mac.empty())) {
    return false;
  }

  const int stableIdMatch = findByStableId(devices, discovered.stableId);
  const int macMatch = findByMac(devices, discovered.mac);
  int found = stableIdMatch >= 0 ? stableIdMatch : macMatch;
  if (found < 0) found = findByIp(devices, discovered.ip);

  if (found < 0) {
    if (devices.size() >= MAX_MANAGED_DEVICES) return false;
    devices.push_back(Device());
    found = static_cast<int>(devices.size() - 1);
  }

  Device& target = devices[static_cast<size_t>(found)];
  if (stableIdMatch >= 0 && macMatch >= 0 && stableIdMatch != macMatch) {
    const size_t duplicate = static_cast<size_t>(macMatch);
    mergeKnownFields(target, devices[duplicate]);
    devices.erase(devices.begin() + duplicate);
    if (duplicate < static_cast<size_t>(found)) --found;
  }
  applyDiscovery(devices[static_cast<size_t>(found)], discovered);
  index = static_cast<size_t>(found);
  return true;
}

}  // namespace sfm
