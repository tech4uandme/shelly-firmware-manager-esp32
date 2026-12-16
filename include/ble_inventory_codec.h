#pragma once

#include <cstddef>

#include <ArduinoJson.h>

#include "ble_inventory.h"

namespace sfm {

bool decodeBleInventory(const char* json, size_t length,
                        BleInventorySnapshot& snapshot);
bool encodeBleInventory(const BleInventorySnapshot& snapshot,
                        JsonDocument& document);

}  // namespace sfm
