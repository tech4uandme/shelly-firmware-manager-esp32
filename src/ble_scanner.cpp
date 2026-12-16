#include "ble_scanner.h"

#include "logger.h"

#include <NimBLEDevice.h>
#include <Arduino.h>

#include <cstring>
#include <new>

namespace sfm {

class BleScanner::Callbacks : public NimBLEScanCallbacks {
 public:
  explicit Callbacks(BleScanner& owner) : owner_(owner) {}

  void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {
    if (!advertisedDevice) return;

    const std::string address = advertisedDevice->getAddress().toString();
    const uint8_t manufacturerCount =
      advertisedDevice->getManufacturerDataCount();
    const std::string manufacturerData = manufacturerCount
      ? advertisedDevice->getManufacturerData(0) : std::string();
    const uint8_t serviceDataCount =
      advertisedDevice->getServiceDataCount();
    std::string bthomeData;
    bool hasBTHomeServiceData = false;
    for (uint8_t i = 0; i < serviceDataCount; ++i) {
      if (advertisedDevice->getServiceDataUUID(i) ==
          NimBLEUUID(static_cast<uint16_t>(0xFCD2))) {
        hasBTHomeServiceData = true;
        bthomeData = advertisedDevice->getServiceData(i);
        break;
      }
    }

    char serviceUuids[MAX_BLE_SERVICE_UUIDS][BLE_SERVICE_UUID_BUFFER_SIZE] = {};
    const uint8_t serviceUuidCount = advertisedDevice->getServiceUUIDCount();
    const size_t copiedUuidCount = serviceUuidCount < MAX_BLE_SERVICE_UUIDS
      ? serviceUuidCount : MAX_BLE_SERVICE_UUIDS;
    for (size_t i = 0; i < copiedUuidCount; ++i) {
      const std::string uuid = advertisedDevice->getServiceUUID(
        static_cast<uint8_t>(i)).toString();
      const size_t length = uuid.size() < BLE_SERVICE_UUID_BUFFER_SIZE - 1
        ? uuid.size() : BLE_SERVICE_UUID_BUFFER_SIZE - 1;
      memcpy(serviceUuids[i], uuid.data(), length);
      serviceUuids[i][length] = '\0';
    }

    BleAdvertisement advertisement;
    advertisement.address = address.c_str();
    advertisement.rssi = advertisedDevice->getRSSI();
    advertisement.manufacturerData =
      reinterpret_cast<const uint8_t*>(manufacturerData.data());
    advertisement.manufacturerDataLength = manufacturerData.size();
    advertisement.manufacturerDataTruncated = manufacturerCount > 1;
    const char* uuidPointers[MAX_BLE_SERVICE_UUIDS] = {};
    for (size_t i = 0; i < copiedUuidCount; ++i) {
      uuidPointers[i] = serviceUuids[i];
    }
    advertisement.serviceUuids = uuidPointers;
    advertisement.serviceUuidCount = copiedUuidCount;
    advertisement.serviceUuidsTruncated = serviceUuidCount > copiedUuidCount;
    if (hasBTHomeServiceData) {
      advertisement.serviceDataUuid = 0xFCD2;
      advertisement.serviceData =
        reinterpret_cast<const uint8_t*>(bthomeData.data());
      advertisement.serviceDataLength = bthomeData.size();
    }
    advertisement.timestampMs = millis();
    owner_.onAdvertisement(advertisement);
  }

  void onScanEnd(const NimBLEScanResults&, int reason) override {
    owner_.onScanEnd(millis(), reason);
  }

 private:
  BleScanner& owner_;
};

BleScanner::BleScanner()
    : mux_(portMUX_INITIALIZER_UNLOCKED),
      inventory_(),
      schedule_(),
      callbacks_(nullptr),
      initialized_(false),
      includeAllDevices_(false),
      cancelRequested_(false) {}

bool BleScanner::initialize() {
  NimBLEDevice::init("ShellyManager-C6");
  NimBLEScan* scan = NimBLEDevice::getScan();
  if (!scan) return false;
  callbacks_ = new (std::nothrow) Callbacks(*this);
  if (!callbacks_) return false;
  scan->setScanCallbacks(callbacks_, false);
  scan->setMaxResults(0);
  portENTER_CRITICAL(&mux_);
  initialized_ = true;
  portEXIT_CRITICAL(&mux_);
  return true;
}

bool BleScanner::start(uint32_t nowMs) {
  reconcileScanState(nowMs);
  portENTER_CRITICAL(&mux_);
  if (!initialized_ || !schedule_.begin(nowMs)) {
    portEXIT_CRITICAL(&mux_);
    return false;
  }
  cancelRequested_ = false;
  portEXIT_CRITICAL(&mux_);

  NimBLEScan* scan = NimBLEDevice::getScan();
  if (!scan) {
    portENTER_CRITICAL(&mux_);
    schedule_.fail(nowMs, -1);
    portEXIT_CRITICAL(&mux_);
    return false;
  }
  scan->setActiveScan(true);
  scan->setInterval(160);
  scan->setWindow(80);
  if (scan->start(BLE_SCAN_WINDOW_MS, false, false)) return true;

  portENTER_CRITICAL(&mux_);
  schedule_.fail(nowMs, -1);
  portEXIT_CRITICAL(&mux_);
  return false;
}

bool BleScanner::stop(uint32_t nowMs) {
  portENTER_CRITICAL(&mux_);
  BleScanSnapshot scanState;
  schedule_.snapshot(nowMs, scanState);
  if (scanState.state != BleScanState::Scanning) {
    portEXIT_CRITICAL(&mux_);
    return false;
  }
  cancelRequested_ = true;
  portEXIT_CRITICAL(&mux_);

  NimBLEScan* scan = NimBLEDevice::getScan();
  if (scan && scan->stop()) return true;

  reconcileScanState(nowMs);
  portENTER_CRITICAL(&mux_);
  BleScanSnapshot updatedState;
  schedule_.snapshot(nowMs, updatedState);
  const bool stopped = updatedState.state != BleScanState::Scanning;
  if (!stopped) cancelRequested_ = false;
  portEXIT_CRITICAL(&mux_);
  return stopped;
}

bool BleScanner::restore(const BleInventorySnapshot& snapshot) {
  portENTER_CRITICAL(&mux_);
  const bool restored = inventory_.restore(snapshot);
  if (restored && !includeAllDevices_) inventory_.removeNonBTHomeDevices();
  portEXIT_CRITICAL(&mux_);
  return restored;
}

bool BleScanner::setIncludeAllDevices(bool includeAllDevices) {
  portENTER_CRITICAL(&mux_);
  const bool changed = includeAllDevices_ != includeAllDevices;
  includeAllDevices_ = includeAllDevices;
  if (changed && !includeAllDevices_) inventory_.removeNonBTHomeDevices();
  portEXIT_CRITICAL(&mux_);
  return changed;
}

bool BleScanner::removeDevice(const char* address) {
  portENTER_CRITICAL(&mux_);
  const bool removed = inventory_.removeDevice(address);
  portEXIT_CRITICAL(&mux_);
  return removed;
}

void BleScanner::snapshot(uint32_t nowMs, BleScannerSnapshot& result) {
  reconcileScanState(nowMs);
  portENTER_CRITICAL(&mux_);
  result.initialized = initialized_;
  result.includeAllDevices = includeAllDevices_;
  schedule_.snapshot(nowMs, result.scan);
  result.deviceCount = inventory_.deviceCount();
  result.observations = inventory_.observations();
  portEXIT_CRITICAL(&mux_);
}

void BleScanner::reconcileScanState(uint32_t nowMs) {
  portENTER_CRITICAL(&mux_);
  BleScanSnapshot state;
  schedule_.snapshot(nowMs, state);
  const bool scanWasRunning = initialized_ &&
    state.state == BleScanState::Scanning;
  portEXIT_CRITICAL(&mux_);
  if (!scanWasRunning) return;

  NimBLEScan* scan = NimBLEDevice::getScan();
  if (!scan || scan->isScanning()) return;

  bool recovered = false;
  portENTER_CRITICAL(&mux_);
  schedule_.snapshot(nowMs, state);
  if (state.state == BleScanState::Scanning) {
    recovered = schedule_.finish(nowMs, -1, cancelRequested_);
    cancelRequested_ = false;
  }
  portEXIT_CRITICAL(&mux_);
  if (recovered) {
    Logger::warning("BLE scan ended without completion callback; state recovered");
  }
}

void BleScanner::inventorySnapshot(BleInventorySnapshot& result) const {
  portENTER_CRITICAL(&mux_);
  inventory_.snapshot(result);
  portEXIT_CRITICAL(&mux_);
}

bool BleScanner::deviceAt(size_t index, BleDeviceRecord& result) const {
  portENTER_CRITICAL(&mux_);
  const bool found = inventory_.deviceAt(index, result);
  portEXIT_CRITICAL(&mux_);
  return found;
}

void BleScanner::onAdvertisement(const BleAdvertisement& advertisement) {
  portENTER_CRITICAL(&mux_);
  BleScanSnapshot state;
  schedule_.snapshot(advertisement.timestampMs, state);
  if (state.state == BleScanState::Scanning) {
    inventory_.observe(advertisement, includeAllDevices_);
  }
  portEXIT_CRITICAL(&mux_);
}

void BleScanner::onScanEnd(uint32_t nowMs, int reason) {
  portENTER_CRITICAL(&mux_);
  schedule_.finish(nowMs, reason, cancelRequested_);
  cancelRequested_ = false;
  portEXIT_CRITICAL(&mux_);
}

}  // namespace sfm
