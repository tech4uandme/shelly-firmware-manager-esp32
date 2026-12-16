#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "device_model.h"
#include "device_store.h"

namespace sfm {

class AppController {
 public:
  static constexpr size_t MAX_DEVICES = MAX_MANAGED_DEVICES;

  bool loadDevices();
  bool saveDevices();
  size_t deviceCount() const;
  Device& deviceAt(size_t index);
  const Device& deviceAt(size_t index) const;
  int findDeviceByIp(const std::string& ip) const;
  bool addOrUpdateDevice(const std::string& ip, const std::string& label,
                         Generation generation, size_t& index);
  bool addOrUpdateDiscoveredDevice(const Device& device, size_t& index);
  bool removeDeviceByIp(const std::string& ip);

 private:
  std::vector<Device> devices_;
  DeviceStore store_;
};

}  // namespace sfm
