#include "bthome_decoder.h"

namespace sfm {
namespace {

uint32_t readUnsignedLittleEndian(const uint8_t* data, size_t length) {
  uint32_t value = 0;
  for (size_t i = 0; i < length; ++i) {
    value |= static_cast<uint32_t>(data[i]) << (8 * i);
  }
  return value;
}

int16_t readSigned16LittleEndian(const uint8_t* data) {
  const uint16_t value = static_cast<uint16_t>(data[0]) |
    static_cast<uint16_t>(static_cast<uint16_t>(data[1]) << 8);
  return static_cast<int16_t>(value);
}

bool getObjectValueLength(uint8_t objectId, const uint8_t* data,
                          size_t remaining, size_t& valueLength) {
  switch (objectId) {
    case 0x00:
    case 0x01:
    case 0x09:
    case 0x0F:
    case 0x10:
    case 0x11:
    case 0x15:
    case 0x16:
    case 0x17:
    case 0x18:
    case 0x19:
    case 0x1A:
    case 0x1B:
    case 0x1C:
    case 0x1D:
    case 0x1E:
    case 0x1F:
    case 0x20:
    case 0x21:
    case 0x22:
    case 0x23:
    case 0x24:
    case 0x25:
    case 0x26:
    case 0x27:
    case 0x28:
    case 0x29:
    case 0x2A:
    case 0x2B:
    case 0x2C:
    case 0x2D:
    case 0x2E:
    case 0x2F:
    case 0x46:
    case 0x57:
    case 0x58:
    case 0x59:
    case 0x60:
    case 0x64:
    case 0x65:
      valueLength = 1;
      return true;
    case 0x02:
    case 0x03:
    case 0x0C:
    case 0x0D:
    case 0x0E:
    case 0x06:
    case 0x07:
    case 0x08:
    case 0x12:
    case 0x13:
    case 0x14:
    case 0x3D:
    case 0x3F:
    case 0x40:
    case 0x41:
    case 0x43:
    case 0x44:
    case 0x45:
    case 0x47:
    case 0x48:
    case 0x49:
    case 0x4A:
    case 0x51:
    case 0x52:
    case 0x56:
    case 0x5A:
    case 0x5D:
    case 0x5E:
    case 0x5F:
    case 0x61:
    case 0xF0:
      valueLength = 2;
      return true;
    case 0x04:
    case 0x05:
    case 0x0A:
    case 0x0B:
    case 0x42:
    case 0x4B:
    case 0xF2:
      valueLength = 3;
      return true;
    case 0x3E:
    case 0x4C:
    case 0x4D:
    case 0x4E:
    case 0x4F:
    case 0x50:
    case 0x55:
    case 0x5B:
    case 0x5C:
    case 0x62:
    case 0x63:
    case 0xF1:
      valueLength = 4;
      return true;
    case 0x3A:
    case 0x3C:
      valueLength = 1;
      return true;
    case 0x3B:
      if (remaining < 1) return false;
      valueLength = 2 + (data[0] & 0x1F);
      return true;
    case 0x53:
    case 0x54:
      if (remaining < 1) return false;
      valueLength = 1 + data[0];
      return true;
    default:
      return false;
  }
}

}  // namespace

BTHomeData decodeBTHomeV2(const uint8_t* data, size_t length, bool truncated) {
  BTHomeData result;
  if (!data || truncated || length < 2) return result;

  const uint8_t deviceInfo = data[0];
  if ((deviceInfo & 0x01) != 0) {
    result.status = BTHomeStatus::Encrypted;
    return result;
  }
  if (((deviceInfo >> 5) & 0x07) != 2) return result;

  BTHomeData decoded;
  size_t offset = 1;
  int previousObjectId = -1;
  while (offset < length) {
    const uint8_t objectId = data[offset++];
    if (objectId < previousObjectId) return result;
    previousObjectId = objectId;

    size_t valueLength = 0;
    if (!getObjectValueLength(objectId, data + offset, length - offset,
                              valueLength)) {
      return result;
    }
    if (length - offset < valueLength) return result;

    const uint32_t value = readUnsignedLittleEndian(data + offset, valueLength);
    switch (objectId) {
      case 0x00:
        decoded.hasPacketId = true;
        decoded.packetId = static_cast<uint8_t>(value);
        break;
      case 0x01:
        if (value > 100) return result;
        decoded.hasBattery = true;
        decoded.batteryPercent = static_cast<uint8_t>(value);
        break;
      case 0x02:
        decoded.hasTemperature = true;
        decoded.temperatureC =
          static_cast<float>(readSigned16LittleEndian(data + offset)) / 100.0f;
        break;
      case 0x03:
        if (value > 10000) return result;
        decoded.hasHumidity = true;
        decoded.humidityPercent = static_cast<float>(value) / 100.0f;
        break;
      case 0x05:
        decoded.hasIlluminance = true;
        decoded.illuminanceLux = static_cast<float>(value) / 100.0f;
        break;
      case 0x11:
        if (value > 1) return result;
        decoded.hasOpening = true;
        decoded.opening = value != 0;
        break;
      case 0x21:
        if (value > 1) return result;
        decoded.hasMotion = true;
        decoded.motionDetected = value != 0;
        break;
      case 0x2D:
        if (value > 1) return result;
        decoded.hasWindow = true;
        decoded.windowOpen = value != 0;
        break;
      case 0x2E:
        if (value > 100) return result;
        decoded.hasHumidity = true;
        decoded.humidityPercent = static_cast<float>(value);
        break;
      case 0x3F:
        decoded.hasRotation = true;
        decoded.rotationDegrees =
          static_cast<float>(readSigned16LittleEndian(data + offset)) / 10.0f;
        break;
      case 0x3A:
        decoded.hasButtonEvent = true;
        decoded.buttonEvent = static_cast<uint8_t>(value);
        break;
      case 0xF0:
        decoded.hasDeviceTypeId = true;
        decoded.deviceTypeId = static_cast<uint16_t>(value);
        break;
      case 0xF1:
        decoded.hasFirmwareVersion = true;
        decoded.firmwareVersion = value;
        break;
    }
    offset += valueLength;
  }

  if (offset == length &&
      (decoded.hasPacketId || decoded.hasBattery ||
       decoded.hasTemperature || decoded.hasHumidity ||
       decoded.hasIlluminance || decoded.hasMotion || decoded.hasOpening ||
       decoded.hasWindow || decoded.hasRotation || decoded.hasButtonEvent ||
       decoded.hasDeviceTypeId || decoded.hasFirmwareVersion)) {
    decoded.status = BTHomeStatus::Decoded;
    return decoded;
  }
  return result;
}

const char* bthomeStatusName(BTHomeStatus status) {
  switch (status) {
    case BTHomeStatus::Decoded: return "decoded";
    case BTHomeStatus::Encrypted: return "encrypted";
    default: return "unknown";
  }
}

}  // namespace sfm
