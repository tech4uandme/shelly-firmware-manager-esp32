#include "shelly_backup_transport.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "shelly_adapter.h"

namespace sfm {
namespace {

class BoundedResponseStream : public Stream {
 public:
  explicit BoundedResponseStream(size_t maxLength) : maxLength_(maxLength) {}

  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  size_t write(uint8_t value) override { return write(&value, 1); }
  size_t write(const uint8_t* bytes, size_t length) override {
    const size_t remaining = maxLength_ - body_.length();
    const size_t accepted = length < remaining ? length : remaining;
    if (accepted) body_.concat(reinterpret_cast<const char*>(bytes), accepted);
    if (accepted != length) overflow_ = true;
    return accepted;
  }

  const String& body() const { return body_; }
  bool overflowed() const { return overflow_; }

 private:
  size_t maxLength_;
  String body_;
  bool overflow_ = false;
};

uint32_t nextRequestId(uint32_t& current) {
  const uint32_t id = current;
  ++current;
  if (current == 0) current = 1;
  return id;
}

BackupErrorCode rpcErrorCode(const char* body, size_t length,
                             BackupErrorCode fallback) {
  JsonDocument document;
  if (!body || !length ||
      deserializeJson(document, body, length,
                      DeserializationOption::NestingLimit(6)) ||
      !document.is<JsonObject>() || document["error"].isUnbound()) {
    return fallback;
  }
  const int code = document["error"]["code"] | 0;
  if (code == 401 || code == 403)
    return BackupErrorCode::AuthenticationRequired;
  if (code == -32601 || code == 404)
    return BackupErrorCode::MethodUnavailable;
  return fallback;
}

bool readProvisioning(JsonVariantConst value, BackupProvisioningState& state) {
  if (!value.is<const char*>()) return false;
  const char* provision = value.as<const char*>();
  if (strcmp(provision, "complete") == 0)
    state = BackupProvisioningState::Complete;
  else if (strcmp(provision, "locked") == 0)
    state = BackupProvisioningState::Locked;
  else if (strcmp(provision, "pending") == 0)
    state = BackupProvisioningState::Pending;
  else if (strcmp(provision, "confirmed") == 0)
    state = BackupProvisioningState::Confirmed;
  else
    return false;
  return true;
}

bool methodIsAvailable(JsonVariantConst methods, const char* method) {
  if (!methods.is<JsonArray>()) return false;
  for (JsonVariantConst item : methods.as<JsonArrayConst>()) {
    if (item.is<const char*>() && strcmp(item.as<const char*>(), method) == 0)
      return true;
  }
  return false;
}

bool backupMethodsAvailable(const char* body, size_t length, bool& available) {
  JsonDocument document;
  if (!body || !length ||
      deserializeJson(document, body, length,
                      DeserializationOption::NestingLimit(6)) ||
      !document.is<JsonObject>()) {
    return false;
  }
  JsonVariantConst methods = document["result"]["methods"];
  if (!methods.is<JsonArray>()) methods = document["methods"];
  if (!methods.is<JsonArray>()) return false;
  available = methodIsAvailable(methods, "Sys.CreateBackup") &&
              methodIsAvailable(methods, "Sys.DownloadBackup");
  return true;
}

std::string makeRpcRequest(uint32_t requestId, const char* method) {
  JsonDocument document;
  document["id"] = requestId;
  document["method"] = method;
  std::string request;
  serializeJson(document, request);
  return request;
}

bool readProvisioningResponse(const std::string& body,
                              BackupProvisioningState& provisioning) {
  JsonDocument document;
  if (deserializeJson(document, body.c_str(), body.size(),
                      DeserializationOption::NestingLimit(6)) ||
      !document.is<JsonObject>()) {
    return false;
  }
  JsonVariantConst result = document["result"];
  if (!result.is<JsonObject>()) result = document.as<JsonVariantConst>();
  return readProvisioning(result["provision"], provisioning);
}

uint32_t boundedTimeout(uint32_t timeoutMs) {
  const uint32_t maxTimeout = 60000;
  return timeoutMs > maxTimeout ? maxTimeout : timeoutMs;
}

}  // namespace

ShellyBackupHttpTransport::ShellyBackupHttpTransport(
    const BackupCapabilityInput& validationPolicy)
  : validationPolicy_(validationPolicy) {}

BackupErrorCode ShellyBackupHttpTransport::postRpc(
    const Device& device, const std::string& payload, uint32_t timeoutMs,
    std::string& response) {
  if (device.ip.empty() || timeoutMs == 0)
    return BackupErrorCode::DeviceUnreachable;

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(static_cast<uint16_t>(boundedTimeout(timeoutMs)));
  const String url = String("http://") + device.ip.c_str() + "/rpc";
  if (!http.begin(client, url)) return BackupErrorCode::DeviceUnreachable;
  http.addHeader("Content-Type", "application/json");
  std::vector<uint8_t> requestBytes(payload.begin(), payload.end());
  const int statusCode = http.POST(requestBytes.data(), requestBytes.size());
  if (statusCode < 200 || statusCode >= 300) {
    http.end();
    return classifyBackupHttpFailure(statusCode);
  }

  const int contentLength = http.getSize();
  if (contentLength > static_cast<int>(MAX_BACKUP_RPC_RESPONSE_BYTES)) {
    http.end();
    return BackupErrorCode::DownloadFailed;
  }
  BoundedResponseStream body(MAX_BACKUP_RPC_RESPONSE_BYTES);
  const int bytesRead = http.writeToStream(&body);
  const bool validBody = bytesRead >= 0 && !body.overflowed() &&
    (contentLength < 0 || bytesRead == contentLength);
  if (validBody) response.assign(body.body().c_str(), body.body().length());
  http.end();
  if (!validBody) return BackupErrorCode::DownloadFailed;
  return rpcErrorCode(response.c_str(), response.size(),
                      BackupErrorCode::None);
}

BackupErrorCode ShellyBackupHttpTransport::inspect(
    const Device& device, BackupCapabilityInput& capability,
    uint32_t timeoutMs) {
  capability = validationPolicy_;
  capability.generation = Generation::Auto;
  capability.reachable = false;
  capability.deviceAuthenticationRequired = false;
  capability.deviceAuthenticationSupported = false;
  capability.provisioning = BackupProvisioningState::Unknown;
  capability.downloadMethod = BackupMethodAvailability::Unknown;

  const uint32_t startedAt = millis();
  const auto remainingTimeout = [&]() -> uint32_t {
    const uint32_t elapsed = millis() - startedAt;
    return elapsed >= timeoutMs ? 0 : timeoutMs - elapsed;
  };
  std::string response;
  uint32_t remaining = remainingTimeout();
  if (remaining == 0) return BackupErrorCode::DeviceUnreachable;
  BackupErrorCode error = postRpc(device,
    makeRpcRequest(nextRequestId(nextRequestId_), "Shelly.GetDeviceInfo"),
    remaining, response);
  if (error == BackupErrorCode::AuthenticationRequired) {
    capability.reachable = true;
    capability.deviceAuthenticationRequired = true;
    return BackupErrorCode::None;
  }
  if (error != BackupErrorCode::None) return error;

  const AdapterResult deviceInfo = parseGen2DeviceInfo(response.c_str());
  if (deviceInfo.error != DeviceError::None)
    return deviceInfo.error == DeviceError::Authentication
      ? BackupErrorCode::AuthenticationRequired : BackupErrorCode::CompatibilityUnknown;
  capability.reachable = true;
  capability.generation = deviceInfo.device.generation;
  capability.modelFirmwareValidated = validationPolicy_.modelFirmwareValidated &&
    !device.model.empty() && device.model == deviceInfo.device.model &&
    !device.firmware.empty() && device.firmware == deviceInfo.device.firmware;

  JsonDocument deviceInfoDocument;
  if (deserializeJson(deviceInfoDocument, response.c_str(), response.size(),
                      DeserializationOption::NestingLimit(6))) {
    return BackupErrorCode::CompatibilityUnknown;
  }
  JsonVariantConst result = deviceInfoDocument["result"];
  if (!result.is<JsonObject>()) result = deviceInfoDocument.as<JsonVariantConst>();
  if (result["auth_en"].is<bool>()) {
    capability.deviceAuthenticationRequired =
      result["auth_en"].as<bool>();
  } else {
    capability.deviceAuthenticationRequired = true;
  }
  if (capability.deviceAuthenticationRequired) return BackupErrorCode::None;
  readProvisioning(result["provision"], capability.provisioning);

  remaining = remainingTimeout();
  if (remaining == 0) return BackupErrorCode::DeviceUnreachable;
  error = postRpc(device, makeRpcRequest(nextRequestId(nextRequestId_),
                                         "Sys.GetStatus"),
                  remaining, response);
  if (error == BackupErrorCode::AuthenticationRequired) {
    capability.reachable = true;
    capability.deviceAuthenticationRequired = true;
    return BackupErrorCode::None;
  }
  if (error == BackupErrorCode::None &&
      capability.provisioning == BackupProvisioningState::Unknown) {
    readProvisioningResponse(response, capability.provisioning);
  } else if (error != BackupErrorCode::None &&
             error != BackupErrorCode::MethodUnavailable) {
    return error;
  }

  remaining = remainingTimeout();
  if (remaining == 0) return BackupErrorCode::DeviceUnreachable;
  error = postRpc(device, makeRpcRequest(nextRequestId(nextRequestId_),
                                         "Shelly.ListMethods"),
                  remaining, response);
  if (error == BackupErrorCode::AuthenticationRequired) {
    capability.reachable = true;
    capability.deviceAuthenticationRequired = true;
    return BackupErrorCode::None;
  }
  if (error == BackupErrorCode::None) {
    bool methodsAvailable = false;
    if (backupMethodsAvailable(response.c_str(), response.size(),
                               methodsAvailable)) {
      capability.downloadMethod = methodsAvailable
        ? BackupMethodAvailability::Available
        : BackupMethodAvailability::Unavailable;
    }
  } else if (error != BackupErrorCode::MethodUnavailable) {
    return error;
  }
  return BackupErrorCode::None;
}

BackupErrorCode ShellyBackupHttpTransport::createBackup(
    const Device& device, uint32_t timeoutMs) {
  std::string response;
  const BackupErrorCode error = postRpc(
    device, makeCreateBackupRpcRequest(nextRequestId(nextRequestId_)),
    timeoutMs, response);
  if (error != BackupErrorCode::None) return error;
  return parseBackupCreateResponse(response.c_str(), response.size());
}

BackupErrorCode ShellyBackupHttpTransport::restartDevice(
    const Device& device, uint32_t timeoutMs) {
  std::string response;
  const BackupErrorCode error = postRpc(
    device, makeRestartRpcRequest(nextRequestId(nextRequestId_)),
    timeoutMs, response);
  return error == BackupErrorCode::None ? BackupErrorCode::None : error;
}

BackupErrorCode ShellyBackupHttpTransport::waitForReconnect(
    const Device& device, uint32_t timeoutMs,
    BackupCancelledCallback cancelled, void* context) {
  const uint32_t startedAt = millis();
  while (millis() - startedAt < timeoutMs) {
    if (cancelled && cancelled(context)) return BackupErrorCode::Cancelled;
    std::string response;
    const uint32_t remaining = timeoutMs - (millis() - startedAt);
    const BackupErrorCode error = postRpc(
      device, makeRpcRequest(nextRequestId(nextRequestId_),
                             "Shelly.GetDeviceInfo"),
      std::min<uint32_t>(remaining, 1000), response);
    if (error == BackupErrorCode::None) return BackupErrorCode::None;
    if (error == BackupErrorCode::AuthenticationRequired)
      return BackupErrorCode::AuthenticationRequired;
    delay(100);
  }
  return BackupErrorCode::ReconnectTimeout;
}

BackupErrorCode ShellyBackupHttpTransport::downloadChunk(
    const Device& device, uint64_t offset, size_t length,
    BackupDownloadChunk& chunk, uint32_t timeoutMs) {
  if (length == 0 || length > MAX_BACKUP_CHUNK_BYTES)
    return BackupErrorCode::TransferLimitExceeded;
  std::string response;
  const BackupErrorCode error = postRpc(
    device, makeDownloadBackupRpcRequest(nextRequestId(nextRequestId_),
                                         offset, length),
    timeoutMs, response);
  if (error != BackupErrorCode::None) return error;
  BackupRpcChunkResult parsed =
    parseBackupDownloadChunk(response.c_str(), response.size());
  if (parsed.errorCode == BackupErrorCode::None) chunk = parsed.chunk;
  return parsed.errorCode;
}

}  // namespace sfm
