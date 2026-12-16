#pragma once

#include "ble_inventory.h"

#include <freertos/FreeRTOS.h>

namespace sfm {

struct BleScannerSnapshot {
  bool initialized = false;
  bool includeAllDevices = false;
  BleScanSnapshot scan;
  size_t deviceCount = 0;
  uint32_t observations = 0;
};

class BleScanner {
 public:
  BleScanner();
  bool initialize();
  bool start(uint32_t nowMs);
  bool stop(uint32_t nowMs);
  bool restore(const BleInventorySnapshot& snapshot);
  bool setIncludeAllDevices(bool includeAllDevices);
  bool removeDevice(const char* address);
  void snapshot(uint32_t nowMs, BleScannerSnapshot& result);
  void inventorySnapshot(BleInventorySnapshot& result) const;
  bool deviceAt(size_t index, BleDeviceRecord& result) const;

 private:
  class Callbacks;
  friend class Callbacks;

  void reconcileScanState(uint32_t nowMs);
  void onAdvertisement(const BleAdvertisement& advertisement);
  void onScanEnd(uint32_t nowMs, int reason);

  mutable portMUX_TYPE mux_;
  BleInventory inventory_;
  BleScanSchedule schedule_;
  Callbacks* callbacks_;
  bool initialized_;
  bool includeAllDevices_;
  bool cancelRequested_;
};

}  // namespace sfm
