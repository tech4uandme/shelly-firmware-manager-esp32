#pragma once

#include "ble_inventory.h"

namespace sfm {

class BleInventoryStore {
 public:
  bool load(BleInventorySnapshot& snapshot);
  bool save(const BleInventorySnapshot& snapshot);

 private:
  bool mount();
  bool mounted_ = false;
};

}  // namespace sfm
