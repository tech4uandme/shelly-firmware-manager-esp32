#pragma once

#include <cstddef>
#include <vector>

#include "device_model.h"

namespace sfm {

bool upsertDiscoveredDevice(std::vector<Device>& devices,
                            const Device& discovered,
                            size_t& index);

}  // namespace sfm
