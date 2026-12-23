#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include <ArduinoJson.h>

#include "device_model.h"

namespace sfm {

static constexpr uint8_t DEVICE_SCHEMA_VERSION = 4;
static constexpr size_t MAX_STORED_DEVICES = MAX_MANAGED_DEVICES;

enum class StoreError : uint8_t {
  None,
  InvalidJson,
  UnsupportedVersion,
  InvalidDocument,
  TooManyDevices
};

bool decodeDevices(const char* json, size_t length, std::vector<Device>& devices,
                   StoreError& error, std::string* detail = nullptr);
bool encodeDevices(const std::vector<Device>& devices, JsonDocument& document);

}  // namespace sfm
