#pragma once

#include <cstddef>
#include <cstdint>

namespace sfm {

enum class BTHomeStatus : uint8_t {
  Unknown,
  Decoded,
  Encrypted
};

struct BTHomeData {
  BTHomeStatus status = BTHomeStatus::Unknown;
  bool hasPacketId = false;
  uint8_t packetId = 0;
  bool hasBattery = false;
  uint8_t batteryPercent = 0;
  bool hasTemperature = false;
  float temperatureC = 0;
  bool hasHumidity = false;
  float humidityPercent = 0;
  bool hasIlluminance = false;
  float illuminanceLux = 0;
  bool hasMotion = false;
  bool motionDetected = false;
  bool hasOpening = false;
  bool opening = false;
  bool hasWindow = false;
  bool windowOpen = false;
  bool hasRotation = false;
  float rotationDegrees = 0;
  bool hasButtonEvent = false;
  uint8_t buttonEvent = 0;
  bool hasDeviceTypeId = false;
  uint16_t deviceTypeId = 0;
  bool hasFirmwareVersion = false;
  uint32_t firmwareVersion = 0;
};

BTHomeData decodeBTHomeV2(const uint8_t* data, size_t length,
                           bool truncated = false);
const char* bthomeStatusName(BTHomeStatus status);

}  // namespace sfm
