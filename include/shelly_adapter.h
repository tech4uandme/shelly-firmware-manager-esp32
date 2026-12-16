#pragma once

#include <string>

#include <ArduinoJson.h>

#include "device_model.h"

namespace sfm {

struct AdapterCapabilities {
  bool supportsUpdateCheck;
  bool supportsStableUpdate;
  bool supportsBetaUpdate;
};

struct AdapterResult {
  DeviceError error = DeviceError::None;
  const char* errorDetail = "";
  Device device;
  bool hasFirmwareStatus = false;
  bool updateAvailable = false;
};

static constexpr int HTTP_RESPONSE_BODY_REJECTED = -12;

AdapterCapabilities capabilities(Generation generation);
AdapterResult parseGen1DeviceInfo(const char* payload);
AdapterResult parseGen1OtaStatus(const char* payload);
AdapterResult parseGen2DeviceInfo(const char* payload);
AdapterResult parseGen2UpdateStatus(const char* payload);
DeviceError parseGen2UpdateStartResponse(const char* payload);

DeviceError classifyHttpFailure(int statusCode);
const char* adapterErrorMessage(DeviceError error);

}  // namespace sfm
