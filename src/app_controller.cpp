#include "app_controller.h"

#include "device_discovery.h"

namespace sfm {

bool AppController::loadDevices() {
  return store_.load(devices_);
}

bool AppController::saveDevices() {
  return store_.save(devices_);
}

size_t AppController::deviceCount() const {
  return devices_.size();
}

Device& AppController::deviceAt(size_t index) {
  return devices_.at(index);
}

const Device& AppController::deviceAt(size_t index) const {
  return devices_.at(index);
}

int AppController::findDeviceByIp(const std::string& ip) const {
  for (size_t i = 0; i < devices_.size(); ++i) {
    if (devices_[i].ip == ip) return static_cast<int>(i);
  }
  return -1;
}

bool AppController::addOrUpdateDevice(const std::string& ip, const std::string& label,
                                      Generation generation, size_t& index) {
  int found = findDeviceByIp(ip);
  if (found < 0) {
    if (devices_.size() >= MAX_DEVICES) return false;
    Device device;
    device.ip = ip;
    devices_.push_back(device);
    found = static_cast<int>(devices_.size() - 1);
  }
  Device& device = devices_[static_cast<size_t>(found)];
  device.label = label;
  device.generation = generation;
  index = static_cast<size_t>(found);
  return true;
}

bool AppController::addOrUpdateDiscoveredDevice(const Device& device, size_t& index) {
  return upsertDiscoveredDevice(devices_, device, index);
}

bool AppController::removeDeviceByIp(const std::string& ip) {
  const int found = findDeviceByIp(ip);
  if (found < 0) return false;
  const size_t index = static_cast<size_t>(found);
  const Device removed = devices_[index];
  devices_.erase(devices_.begin() + index);
  if (store_.save(devices_)) return true;
  devices_.insert(devices_.begin() + index, removed);
  return false;
}

}  // namespace sfm
