#pragma once

#include <vector>

#include "device_model.h"

namespace sfm {

class DeviceStore {
 public:
  bool mount();
  bool load(std::vector<Device>& devices);
  bool save(const std::vector<Device>& devices);

  private:
   bool mounted_ = false;
};

}  // namespace sfm
