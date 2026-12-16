#pragma once

#include "bthome_decoder.h"

#include <cstddef>
#include <cstdint>

namespace sfm {

static constexpr size_t MAX_BLE_DEVICES = 50;
static constexpr size_t MAX_BLE_MANUFACTURER_DATA_BYTES = 24;
static constexpr size_t MAX_BLE_BTHOME_DATA_BYTES = 24;
static constexpr size_t MAX_BLE_SERVICE_UUIDS = 4;
static constexpr size_t BLE_ADDRESS_BUFFER_SIZE = 18;
static constexpr size_t BLE_MANUFACTURER_HEX_BUFFER_SIZE =
  MAX_BLE_MANUFACTURER_DATA_BYTES * 2 + 1;
static constexpr size_t BLE_BTHOME_HEX_BUFFER_SIZE =
  MAX_BLE_BTHOME_DATA_BYTES * 2 + 1;
static constexpr size_t BLE_SERVICE_UUID_BUFFER_SIZE = 37;
static constexpr uint32_t BLE_SCAN_WINDOW_MS = 8000;
static constexpr uint32_t BLE_SCAN_PAUSE_MS = 2000;

struct BleAdvertisement {
  const char* address = nullptr;
  int8_t rssi = 0;
  const uint8_t* manufacturerData = nullptr;
  size_t manufacturerDataLength = 0;
  bool manufacturerDataTruncated = false;
  const char* const* serviceUuids = nullptr;
  size_t serviceUuidCount = 0;
  bool serviceUuidsTruncated = false;
  uint16_t serviceDataUuid = 0;
  const uint8_t* serviceData = nullptr;
  size_t serviceDataLength = 0;
  bool serviceDataTruncated = false;
  uint32_t timestampMs = 0;
};

struct BleDeviceRecord {
  char address[BLE_ADDRESS_BUFFER_SIZE] = {};
  int8_t rssi = 0;
  char manufacturerDataHex[BLE_MANUFACTURER_HEX_BUFFER_SIZE] = {};
  uint8_t manufacturerDataBytes = 0;
  bool manufacturerDataTruncated = false;
  char bthomeDataHex[BLE_BTHOME_HEX_BUFFER_SIZE] = {};
  uint8_t bthomeDataBytes = 0;
  bool bthomeDataTruncated = false;
  BTHomeData bthome;
  char serviceUuids[MAX_BLE_SERVICE_UUIDS][BLE_SERVICE_UUID_BUFFER_SIZE] = {};
  uint8_t serviceUuidCount = 0;
  bool serviceUuidsTruncated = false;
  uint32_t lastSeenMs = 0;
  uint16_t sightings = 0;
  bool rawOnly = true;
};

struct BleInventorySnapshot {
  BleDeviceRecord devices[MAX_BLE_DEVICES] = {};
  size_t deviceCount = 0;
  uint32_t observations = 0;
};

class BleInventory {
 public:
  bool observe(const BleAdvertisement& advertisement,
               bool includeAllDevices = true);
  bool restore(const BleInventorySnapshot& snapshot);
  size_t removeNonBTHomeDevices();
  bool removeDevice(const char* address);
  void clear();
  size_t deviceCount() const;
  uint32_t observations() const;
  bool deviceAt(size_t index, BleDeviceRecord& result) const;
  void snapshot(BleInventorySnapshot& result) const;

 private:
  BleDeviceRecord devices_[MAX_BLE_DEVICES] = {};
  size_t deviceCount_ = 0;
  uint32_t observations_ = 0;
};

enum class BleScanState : uint8_t {
  Idle,
  Scanning,
  Paused,
  Cancelled,
  Error
};

struct BleScanSnapshot {
  BleScanState state = BleScanState::Idle;
  uint32_t startedMs = 0;
  uint32_t finishedMs = 0;
  uint32_t pauseUntilMs = 0;
  int endReason = 0;
};

class BleScanSchedule {
 public:
  bool canStart(uint32_t nowMs) const;
  bool begin(uint32_t nowMs);
  bool finish(uint32_t nowMs, int reason, bool cancelled);
  void fail(uint32_t nowMs, int reason);
  void snapshot(uint32_t nowMs, BleScanSnapshot& result) const;

 private:
  BleScanSnapshot state_;
};

const char* bleScanStateName(BleScanState state, uint32_t nowMs,
                             uint32_t pauseUntilMs);

}  // namespace sfm
