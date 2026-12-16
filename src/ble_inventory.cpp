#include "ble_inventory.h"

#include <cstring>

namespace sfm {
namespace {

bool sameAddress(const char* left, const char* right) {
  if (!left || !right) return false;
  while (*left && *right) {
    char a = *left++;
    char b = *right++;
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
    if (a != b) return false;
  }
  return *left == *right;
}

bool copyBounded(char* target, size_t capacity, const char* source) {
  if (!target || !capacity || !source || !source[0]) return false;
  size_t length = 0;
  while (source[length] && length + 1 < capacity) ++length;
  if (source[length]) return false;
  memcpy(target, source, length);
  target[length] = '\0';
  return true;
}

bool hasServiceUuid(const BleDeviceRecord& device, const char* uuid) {
  for (size_t i = 0; i < device.serviceUuidCount; ++i) {
    if (strcmp(device.serviceUuids[i], uuid) == 0) return true;
  }
  return false;
}

bool isBTHomeUuid(const char* uuid) {
  if (!uuid) return false;
  const char* const shortUuid = "fcd2";
  size_t length = 0;
  while (uuid[length]) ++length;
  if (length == 4) {
    for (size_t i = 0; i < length; ++i) {
      char value = uuid[i];
      if (value >= 'A' && value <= 'Z') value = static_cast<char>(value - 'A' + 'a');
      if (value != shortUuid[i]) return false;
    }
    return true;
  }
  static const char canonicalUuid[] = "0000fcd2-0000-1000-8000-00805f9b34fb";
  if (length != sizeof(canonicalUuid) - 1) return false;
  for (size_t i = 0; i < length; ++i) {
    char value = uuid[i];
    if (value >= 'A' && value <= 'Z') value = static_cast<char>(value - 'A' + 'a');
    if (value != canonicalUuid[i]) return false;
  }
  return true;
}

bool isBTHomeAdvertisement(const BleAdvertisement& advertisement) {
  if (advertisement.serviceDataUuid == 0xFCD2) return true;
  for (size_t i = 0; advertisement.serviceUuids &&
       i < advertisement.serviceUuidCount; ++i) {
    if (isBTHomeUuid(advertisement.serviceUuids[i])) return true;
  }
  return false;
}

bool isBTHomeDevice(const BleDeviceRecord& device) {
  if (device.bthomeDataBytes) return true;
  for (size_t i = 0; i < device.serviceUuidCount; ++i) {
    if (isBTHomeUuid(device.serviceUuids[i])) return true;
  }
  return false;
}

void mergeManufacturerData(BleDeviceRecord& device,
                           const BleAdvertisement& advertisement) {
  device.manufacturerDataTruncated =
    device.manufacturerDataTruncated || advertisement.manufacturerDataTruncated;
  if (!advertisement.manufacturerData || !advertisement.manufacturerDataLength) return;
  const size_t count = advertisement.manufacturerDataLength <
      MAX_BLE_MANUFACTURER_DATA_BYTES
    ? advertisement.manufacturerDataLength : MAX_BLE_MANUFACTURER_DATA_BYTES;
  static const char HEX[] = "0123456789ABCDEF";
  for (size_t i = 0; i < count; ++i) {
    device.manufacturerDataHex[i * 2] =
      HEX[(advertisement.manufacturerData[i] >> 4) & 0x0F];
    device.manufacturerDataHex[i * 2 + 1] =
      HEX[advertisement.manufacturerData[i] & 0x0F];
  }
  device.manufacturerDataHex[count * 2] = '\0';
  device.manufacturerDataBytes = static_cast<uint8_t>(count);
  device.manufacturerDataTruncated = device.manufacturerDataTruncated ||
    advertisement.manufacturerDataLength > MAX_BLE_MANUFACTURER_DATA_BYTES;
}

void mergeServiceUuids(BleDeviceRecord& device,
                       const BleAdvertisement& advertisement) {
  device.serviceUuidsTruncated =
    device.serviceUuidsTruncated || advertisement.serviceUuidsTruncated;
  for (size_t i = 0; i < advertisement.serviceUuidCount; ++i) {
    const char* uuid = advertisement.serviceUuids
      ? advertisement.serviceUuids[i] : nullptr;
    if (!uuid || !uuid[0] || hasServiceUuid(device, uuid)) continue;
    if (device.serviceUuidCount >= MAX_BLE_SERVICE_UUIDS) {
      device.serviceUuidsTruncated = true;
      continue;
    }
    char (&target)[BLE_SERVICE_UUID_BUFFER_SIZE] =
      device.serviceUuids[device.serviceUuidCount];
    if (copyBounded(target, sizeof(target), uuid)) {
      ++device.serviceUuidCount;
    } else {
      device.serviceUuidsTruncated = true;
    }
  }
  if (advertisement.serviceDataUuid == 0xFCD2) {
    bool hasBTHomeUuid = false;
    for (size_t i = 0; i < device.serviceUuidCount; ++i) {
      if (isBTHomeUuid(device.serviceUuids[i])) {
        hasBTHomeUuid = true;
        break;
      }
    }
    if (!hasBTHomeUuid) {
      if (device.serviceUuidCount >= MAX_BLE_SERVICE_UUIDS) {
        device.serviceUuidsTruncated = true;
      } else {
        if (copyBounded(device.serviceUuids[device.serviceUuidCount],
                        sizeof(device.serviceUuids[0]), "fcd2")) {
          ++device.serviceUuidCount;
        } else {
          device.serviceUuidsTruncated = true;
        }
      }
    }
  }
}

void mergeBTHomeData(BleDeviceRecord& device,
                     const BleAdvertisement& advertisement) {
  if (advertisement.serviceDataUuid != 0xFCD2 ||
      !advertisement.serviceData || !advertisement.serviceDataLength) {
    return;
  }
  const size_t count = advertisement.serviceDataLength <
      MAX_BLE_BTHOME_DATA_BYTES
    ? advertisement.serviceDataLength : MAX_BLE_BTHOME_DATA_BYTES;
  static const char HEX[] = "0123456789ABCDEF";
  for (size_t i = 0; i < count; ++i) {
    device.bthomeDataHex[i * 2] =
      HEX[(advertisement.serviceData[i] >> 4) & 0x0F];
    device.bthomeDataHex[i * 2 + 1] =
      HEX[advertisement.serviceData[i] & 0x0F];
  }
  device.bthomeDataHex[count * 2] = '\0';
  device.bthomeDataBytes = static_cast<uint8_t>(count);
  device.bthomeDataTruncated = advertisement.serviceDataTruncated ||
    advertisement.serviceDataLength > MAX_BLE_BTHOME_DATA_BYTES;
  device.bthome = decodeBTHomeV2(advertisement.serviceData, count,
                                 device.bthomeDataTruncated);
  device.rawOnly = device.bthome.status != BTHomeStatus::Decoded;
}

}  // namespace

bool BleInventory::observe(const BleAdvertisement& advertisement,
                           bool includeAllDevices) {
  if (!advertisement.address || !advertisement.address[0]) return false;
  if (!includeAllDevices && !isBTHomeAdvertisement(advertisement)) return false;
  char normalizedAddress[BLE_ADDRESS_BUFFER_SIZE] = {};
  if (!copyBounded(normalizedAddress, sizeof(normalizedAddress),
                   advertisement.address)) {
    return false;
  }

  ++observations_;
  size_t index = deviceCount_;
  for (size_t i = 0; i < deviceCount_; ++i) {
    if (sameAddress(devices_[i].address, normalizedAddress)) {
      index = i;
      break;
    }
  }
  if (index == deviceCount_) {
    if (deviceCount_ < MAX_BLE_DEVICES) {
      ++deviceCount_;
    } else {
      size_t oldest = 0;
      uint32_t greatestAge = 0;
      for (size_t i = 0; i < deviceCount_; ++i) {
        const uint32_t age = advertisement.timestampMs - devices_[i].lastSeenMs;
        if (age >= greatestAge) {
          greatestAge = age;
          oldest = i;
        }
      }
      index = oldest;
    }
    devices_[index] = BleDeviceRecord();
    memcpy(devices_[index].address, normalizedAddress,
           sizeof(devices_[index].address));
  }

  BleDeviceRecord& device = devices_[index];
  device.rssi = advertisement.rssi;
  device.lastSeenMs = advertisement.timestampMs;
  if (device.sightings < UINT16_MAX) ++device.sightings;
  mergeManufacturerData(device, advertisement);
  mergeServiceUuids(device, advertisement);
  mergeBTHomeData(device, advertisement);
  return true;
}

bool BleInventory::restore(const BleInventorySnapshot& snapshot) {
  if (snapshot.deviceCount > MAX_BLE_DEVICES) return false;
  for (size_t i = 0; i < snapshot.deviceCount; ++i) {
    const BleDeviceRecord& device = snapshot.devices[i];
    if (!device.address[0] ||
        !memchr(device.address, '\0', sizeof(device.address)) ||
        device.manufacturerDataBytes > MAX_BLE_MANUFACTURER_DATA_BYTES ||
        device.bthomeDataBytes > MAX_BLE_BTHOME_DATA_BYTES ||
        device.serviceUuidCount > MAX_BLE_SERVICE_UUIDS ||
        !memchr(device.manufacturerDataHex, '\0',
                sizeof(device.manufacturerDataHex)) ||
        !memchr(device.bthomeDataHex, '\0', sizeof(device.bthomeDataHex))) {
      return false;
    }
    for (size_t uuid = 0; uuid < device.serviceUuidCount; ++uuid) {
      if (!device.serviceUuids[uuid][0] ||
          !memchr(device.serviceUuids[uuid], '\0',
                  sizeof(device.serviceUuids[uuid]))) {
        return false;
      }
    }
  }
  memcpy(devices_, snapshot.devices, sizeof(devices_));
  deviceCount_ = snapshot.deviceCount;
  observations_ = snapshot.observations;
  return true;
}

size_t BleInventory::removeNonBTHomeDevices() {
  size_t removed = 0;
  for (size_t i = 0; i < deviceCount_;) {
    if (isBTHomeDevice(devices_[i])) {
      ++i;
      continue;
    }
    for (size_t next = i + 1; next < deviceCount_; ++next) {
      devices_[next - 1] = devices_[next];
    }
    devices_[--deviceCount_] = BleDeviceRecord();
    ++removed;
  }
  return removed;
}

bool BleInventory::removeDevice(const char* address) {
  if (!address || !address[0]) return false;
  for (size_t i = 0; i < deviceCount_; ++i) {
    if (!sameAddress(devices_[i].address, address)) continue;
    for (size_t next = i + 1; next < deviceCount_; ++next) {
      devices_[next - 1] = devices_[next];
    }
    devices_[--deviceCount_] = BleDeviceRecord();
    return true;
  }
  return false;
}

void BleInventory::clear() {
  memset(devices_, 0, sizeof(devices_));
  deviceCount_ = 0;
  observations_ = 0;
}

size_t BleInventory::deviceCount() const {
  return deviceCount_;
}

uint32_t BleInventory::observations() const {
  return observations_;
}

bool BleInventory::deviceAt(size_t index, BleDeviceRecord& result) const {
  if (index >= deviceCount_) return false;
  result = devices_[index];
  return true;
}

void BleInventory::snapshot(BleInventorySnapshot& result) const {
  result.deviceCount = deviceCount_;
  result.observations = observations_;
  memcpy(result.devices, devices_, sizeof(devices_));
}

bool BleScanSchedule::canStart(uint32_t nowMs) const {
  if (state_.state == BleScanState::Scanning) return false;
  if (state_.state == BleScanState::Paused ||
      state_.state == BleScanState::Cancelled ||
      state_.state == BleScanState::Error) {
    return static_cast<int32_t>(nowMs - state_.pauseUntilMs) >= 0;
  }
  return true;
}

bool BleScanSchedule::begin(uint32_t nowMs) {
  if (!canStart(nowMs)) return false;
  state_.state = BleScanState::Scanning;
  state_.startedMs = nowMs;
  state_.finishedMs = 0;
  state_.pauseUntilMs = 0;
  state_.endReason = 0;
  return true;
}

bool BleScanSchedule::finish(uint32_t nowMs, int reason, bool cancelled) {
  if (state_.state != BleScanState::Scanning) return false;
  state_.state = cancelled ? BleScanState::Cancelled : BleScanState::Paused;
  state_.finishedMs = nowMs;
  state_.pauseUntilMs = nowMs + BLE_SCAN_PAUSE_MS;
  state_.endReason = reason;
  return true;
}

void BleScanSchedule::fail(uint32_t nowMs, int reason) {
  state_.state = BleScanState::Error;
  state_.finishedMs = nowMs;
  state_.pauseUntilMs = nowMs + BLE_SCAN_PAUSE_MS;
  state_.endReason = reason;
}

void BleScanSchedule::snapshot(uint32_t nowMs, BleScanSnapshot& result) const {
  result = state_;
  if ((result.state == BleScanState::Paused ||
       result.state == BleScanState::Cancelled) &&
      static_cast<int32_t>(nowMs - result.pauseUntilMs) >= 0) {
    result.state = BleScanState::Idle;
  }
}

const char* bleScanStateName(BleScanState state, uint32_t nowMs,
                             uint32_t pauseUntilMs) {
  switch (state) {
    case BleScanState::Scanning: return "scanning";
    case BleScanState::Paused:
      return static_cast<int32_t>(nowMs - pauseUntilMs) < 0 ? "paused" : "idle";
    case BleScanState::Cancelled:
      return static_cast<int32_t>(nowMs - pauseUntilMs) < 0 ? "cancelled" : "idle";
    case BleScanState::Error: return "error";
    default: return "idle";
  }
}

}  // namespace sfm
