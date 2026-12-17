#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "backup_model.h"

namespace sfm {

static constexpr size_t MAX_BACKUP_RPC_RESPONSE_BYTES = 4096;
static constexpr size_t MAX_BACKUP_CHUNK_BYTES = 1024;
static constexpr size_t MAX_BACKUP_BASE64_BYTES =
  ((MAX_BACKUP_CHUNK_BYTES + 2) / 3) * 4;

struct BackupDownloadChunk {
  std::vector<uint8_t> bytes;
  uint64_t remainingBytes = 0;
};

struct BackupRpcChunkResult {
  BackupErrorCode errorCode = BackupErrorCode::None;
  BackupDownloadChunk chunk;
};

struct BackupRestoreManifest {
  std::string model;
  std::string appName;
  std::string firmwareVersion;
  bool encrypted = false;
};

bool decodeBackupBase64(const char* encoded, size_t encodedLength,
                        uint8_t* output, size_t outputCapacity,
                        size_t& outputLength);
BackupRpcChunkResult parseBackupDownloadChunk(const char* json, size_t length);
bool parseBackupReadyStatusResponse(const char* json, size_t length);
BackupErrorCode parseBackupCreateResponse(const char* json, size_t length,
                                          bool encrypted,
                                          std::string& encryptionKey);
BackupErrorCode parseBackupUploadResponse(
  const char* json, size_t length, bool finalChunk,
  BackupRestoreManifest* manifest);
BackupErrorCode parseBackupRestoreResponse(const char* json, size_t length);
BackupErrorCode classifyBackupHttpFailure(int statusCode);
std::string makeCreateBackupRpcRequest(uint32_t requestId, bool encrypted);
std::string makeDownloadBackupRpcRequest(uint32_t requestId, uint64_t offset,
                                         size_t length);
std::string makeRestartRpcRequest(uint32_t requestId);
std::string makeUploadBackupRpcRequest(uint32_t requestId, uint64_t offset,
                                       const uint8_t* bytes, size_t length,
                                       bool finalChunk);
std::string makeRestoreBackupRpcRequest(uint32_t requestId,
                                        const std::string& key);

}  // namespace sfm
