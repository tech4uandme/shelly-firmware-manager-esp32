#include "backup_transport.h"

#include <ArduinoJson.h>
#include <cstring>

namespace sfm {
namespace {

int base64Value(char value) {
  if (value >= 'A' && value <= 'Z') return value - 'A';
  if (value >= 'a' && value <= 'z') return value - 'a' + 26;
  if (value >= '0' && value <= '9') return value - '0' + 52;
  if (value == '+') return 62;
  if (value == '/') return 63;
  return -1;
}

BackupErrorCode rpcErrorCode(JsonVariantConst error, BackupErrorCode fallback) {
  if (!error.is<JsonObjectConst>()) return fallback;
  const int code = error["code"] | 0;
  if (code == 401 || code == 403) return BackupErrorCode::AuthenticationRequired;
  if (code == -32601 || code == 404) return BackupErrorCode::MethodUnavailable;
  return fallback;
}

bool parseJsonObject(const char* json, size_t length, JsonDocument& document) {
  return json && length > 0 && length <= MAX_BACKUP_RPC_RESPONSE_BYTES &&
    !deserializeJson(document, json, length, DeserializationOption::NestingLimit(6)) &&
    document.is<JsonObject>();
}

}  // namespace

bool decodeBackupBase64(const char* encoded, size_t encodedLength,
                        uint8_t* output, size_t outputCapacity,
                        size_t& outputLength) {
  outputLength = 0;
  if (!encoded || !output || encodedLength == 0 ||
      encodedLength > MAX_BACKUP_BASE64_BYTES || encodedLength % 4 != 0) {
    return false;
  }

  for (size_t offset = 0; offset < encodedLength; offset += 4) {
    const bool finalGroup = offset + 4 == encodedLength;
    const int first = base64Value(encoded[offset]);
    const int second = base64Value(encoded[offset + 1]);
    if (first < 0 || second < 0) return false;

    const char thirdChar = encoded[offset + 2];
    const char fourthChar = encoded[offset + 3];
    const bool thirdPadding = thirdChar == '=';
    const bool fourthPadding = fourthChar == '=';
    if ((!finalGroup && (thirdPadding || fourthPadding)) ||
        (thirdPadding && !fourthPadding)) {
      return false;
    }

    const int third = thirdPadding ? 0 : base64Value(thirdChar);
    const int fourth = fourthPadding ? 0 : base64Value(fourthChar);
    if (third < 0 || fourth < 0 ||
        (thirdPadding && (second & 0x0f) != 0) ||
        (fourthPadding && !thirdPadding && (third & 0x03) != 0)) {
      return false;
    }

    const size_t bytesInGroup = thirdPadding ? 1 : (fourthPadding ? 2 : 3);
    if (outputLength > outputCapacity ||
        bytesInGroup > outputCapacity - outputLength) return false;
    output[outputLength++] = static_cast<uint8_t>((first << 2) | (second >> 4));
    if (bytesInGroup > 1) {
      output[outputLength++] =
        static_cast<uint8_t>((second << 4) | (third >> 2));
    }
    if (bytesInGroup > 2) {
      output[outputLength++] =
        static_cast<uint8_t>((third << 6) | fourth);
    }
  }
  return outputLength > 0;
}

BackupRpcChunkResult parseBackupDownloadChunk(const char* json, size_t length) {
  BackupRpcChunkResult parsed;
  JsonDocument document;
  if (!parseJsonObject(json, length, document)) {
    parsed.errorCode = BackupErrorCode::DownloadFailed;
    return parsed;
  }
  if (!document["error"].isUnbound()) {
    parsed.errorCode = rpcErrorCode(document["error"], BackupErrorCode::DownloadFailed);
    return parsed;
  }
  JsonVariantConst result = document["result"];
  if (!result.is<JsonObjectConst>()) result = document.as<JsonVariantConst>();
  if (!result.is<JsonObjectConst>() || !result["data"].is<const char*>() ||
      !result["left"].is<uint64_t>()) {
    parsed.errorCode = BackupErrorCode::IncompleteTransfer;
    return parsed;
  }

  const char* data = result["data"].as<const char*>();
  const size_t encodedLength = strlen(data);
  parsed.chunk.remainingBytes = result["left"].as<uint64_t>();
  if (encodedLength == 0) {
    parsed.errorCode = parsed.chunk.remainingBytes == 0
      ? BackupErrorCode::None : BackupErrorCode::IncompleteTransfer;
    return parsed;
  }
  uint8_t decoded[MAX_BACKUP_CHUNK_BYTES];
  size_t decodedLength = 0;
  if (!decodeBackupBase64(data, encodedLength, decoded, sizeof(decoded),
                          decodedLength)) {
    parsed.errorCode = BackupErrorCode::IntegrityCheckFailed;
    return parsed;
  }
  parsed.chunk.bytes.assign(decoded, decoded + decodedLength);
  return parsed;
}

bool parseBackupReadyStatusResponse(const char* json, size_t length) {
  JsonDocument document;
  if (!parseJsonObject(json, length, document)) return false;
  JsonVariantConst status = document["result"];
  if (!status.is<JsonObjectConst>())
    status = document.as<JsonVariantConst>();
  return !status["backup"].isUnbound() && !status["backup"].isNull();
}

BackupErrorCode parseBackupCreateResponse(const char* json, size_t length,
                                          bool encrypted,
                                          std::string& encryptionKey) {
  encryptionKey.clear();
  JsonDocument document;
  if (!parseJsonObject(json, length, document)) return BackupErrorCode::CreateFailed;
  if (!document["error"].isUnbound())
    return rpcErrorCode(document["error"], BackupErrorCode::CreateFailed);
  const JsonVariantConst result = document["result"];
  if (!result.is<JsonObjectConst>() || !result["restart_required"].is<bool>() ||
      !result["restart_required"].as<bool>()) {
    return BackupErrorCode::CreateFailed;
  }
  if (!encrypted) return BackupErrorCode::None;

  if (!result["key"].is<const char*>()) return BackupErrorCode::CreateFailed;
  const char* key = result["key"].as<const char*>();
  const size_t keyLength = strlen(key);
  if (!keyLength || keyLength > 128) return BackupErrorCode::CreateFailed;
  for (size_t index = 0; index < keyLength; ++index) {
    const unsigned char value = static_cast<unsigned char>(key[index]);
    if (value < 0x20 || value > 0x7e) return BackupErrorCode::CreateFailed;
  }
  encryptionKey.assign(key, keyLength);
  return BackupErrorCode::None;
}

BackupErrorCode parseBackupUploadResponse(
    const char* json, size_t length, bool finalChunk,
    BackupRestoreManifest* manifest) {
  JsonDocument document;
  if (!parseJsonObject(json, length, document))
    return BackupErrorCode::IntegrityCheckFailed;
  if (!document["error"].isUnbound())
    return rpcErrorCode(document["error"], BackupErrorCode::IntegrityCheckFailed);
  if (!finalChunk) return BackupErrorCode::None;
  if (document["result"].isUnbound())
    return BackupErrorCode::IntegrityCheckFailed;
  const JsonVariantConst result = document["result"];
  if (!result.is<JsonObjectConst>())
    return BackupErrorCode::IntegrityCheckFailed;

  const JsonVariantConst archived = result["manifest"];
  if (!manifest || !archived.is<JsonObjectConst>() ||
      !archived["model"].is<const char*>() ||
      !archived["app_name"].is<const char*>() ||
      !archived["fw_ver"].is<const char*>() ||
      !archived["encrypt"].is<bool>()) {
    return BackupErrorCode::IntegrityCheckFailed;
  }
  const char* model = archived["model"].as<const char*>();
  const char* appName = archived["app_name"].as<const char*>();
  const char* firmwareVersion = archived["fw_ver"].as<const char*>();
  if (!model[0] || strlen(model) > 64 || !appName[0] ||
      strlen(appName) > 64 || !firmwareVersion[0] ||
      strlen(firmwareVersion) > 64) {
    return BackupErrorCode::IntegrityCheckFailed;
  }
  manifest->model = model;
  manifest->appName = appName;
  manifest->firmwareVersion = firmwareVersion;
  manifest->encrypted = archived["encrypt"].as<bool>();
  return BackupErrorCode::None;
}

BackupErrorCode parseBackupRestoreResponse(const char* json, size_t length) {
  JsonDocument document;
  if (!parseJsonObject(json, length, document))
    return BackupErrorCode::DownloadFailed;
  if (!document["error"].isUnbound())
    return rpcErrorCode(document["error"], BackupErrorCode::DownloadFailed);
  return !document["result"].isUnbound()
    ? BackupErrorCode::None : BackupErrorCode::DownloadFailed;
}

BackupErrorCode classifyBackupHttpFailure(int statusCode) {
  if (statusCode == 401 || statusCode == 403)
    return BackupErrorCode::AuthenticationRequired;
  if (statusCode == 404) return BackupErrorCode::MethodUnavailable;
  if (statusCode == 413) return BackupErrorCode::TransferLimitExceeded;
  if (statusCode == 408 || statusCode == -1)
    return BackupErrorCode::DeviceUnreachable;
  if (statusCode >= 500) return BackupErrorCode::DeviceUnreachable;
  return BackupErrorCode::DownloadFailed;
}

std::string makeCreateBackupRpcRequest(uint32_t requestId, bool encrypted) {
  JsonDocument document;
  document["id"] = requestId;
  document["method"] = "Sys.CreateBackup";
  document["params"]["encrypt"] = encrypted;
  std::string request;
  serializeJson(document, request);
  return request;
}

std::string makeDownloadBackupRpcRequest(uint32_t requestId, uint64_t offset,
                                         size_t length) {
  JsonDocument document;
  document["id"] = requestId;
  document["method"] = "Sys.DownloadBackup";
  document["params"]["offset"] = offset;
  document["params"]["len"] = length;
  std::string request;
  serializeJson(document, request);
  return request;
}

std::string makeRestartRpcRequest(uint32_t requestId) {
  JsonDocument document;
  document["id"] = requestId;
  document["method"] = "Shelly.Reboot";
  std::string request;
  serializeJson(document, request);
  return request;
}

std::string makeUploadBackupRpcRequest(uint32_t requestId, uint64_t offset,
                                       const uint8_t* bytes, size_t length,
                                       bool finalChunk) {
  static const char digits[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (!bytes || length == 0) return std::string();
  std::string encoded;
  encoded.reserve(((length + 2) / 3) * 4);
  for (size_t index = 0; index < length; index += 3) {
    const size_t remaining = length - index;
    const uint32_t value =
      (static_cast<uint32_t>(bytes[index]) << 16) |
      (remaining > 1 ? static_cast<uint32_t>(bytes[index + 1]) << 8 : 0) |
      (remaining > 2 ? static_cast<uint32_t>(bytes[index + 2]) : 0);
    encoded.push_back(digits[(value >> 18) & 0x3f]);
    encoded.push_back(digits[(value >> 12) & 0x3f]);
    encoded.push_back(remaining > 1 ? digits[(value >> 6) & 0x3f] : '=');
    encoded.push_back(remaining > 2 ? digits[value & 0x3f] : '=');
  }

  JsonDocument document;
  document["id"] = requestId;
  document["method"] = "Sys.UploadBackup";
  document["params"]["offset"] = offset;
  document["params"]["data"] = encoded;
  if (finalChunk) document["params"]["final"] = true;
  std::string request;
  serializeJson(document, request);
  return request;
}

std::string makeRestoreBackupRpcRequest(uint32_t requestId,
                                        const std::string& key) {
  JsonDocument document;
  document["id"] = requestId;
  document["method"] = "Sys.RestoreBackup";
  if (!key.empty()) document["params"]["key"] = key;
  std::string request;
  serializeJson(document, request);
  return request;
}

}  // namespace sfm
