#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "backup_model.h"
#include "backup_transport.h"

namespace sfm {

static constexpr size_t MAX_BACKUP_RESTORE_ARCHIVE_BYTES = 1024 * 1024;
static constexpr size_t BACKUP_RESTORE_KEY_MAX_LENGTH = 128;

class BackupRestoreTransport {
 public:
  virtual ~BackupRestoreTransport() {}
  virtual BackupErrorCode inspectRestoreTarget(const Device& device,
                                               std::string& appName,
                                               uint32_t timeoutMs) = 0;
  virtual BackupErrorCode uploadRestoreChunk(
    const Device& device, uint64_t offset, const uint8_t* bytes,
    size_t length, bool finalChunk, BackupRestoreManifest* manifest,
    uint32_t timeoutMs) = 0;
  virtual BackupErrorCode restoreBackup(const Device& device,
                                        const std::string& key,
                                        uint32_t timeoutMs) = 0;
};

class BackupRestoreService {
 public:
  explicit BackupRestoreService(BackupRestoreTransport& transport);

  BackupErrorCode begin(const Device& device, const std::string& key,
                        uint32_t timeoutMs);
  BackupErrorCode append(const uint8_t* bytes, size_t length,
                         uint32_t timeoutMs);
  BackupErrorCode finish(uint32_t timeoutMs);
  void reset();
  uint64_t receivedBytes() const { return receivedBytes_; }
  bool restoreAttempted() const { return restoreAttempted_; }

 private:
  BackupErrorCode appendChunk(const uint8_t* bytes, size_t length,
                              uint32_t timeoutMs);
  BackupErrorCode sendPendingChunk(bool finalChunk, uint32_t timeoutMs);
  bool hasValidZipPrefix() const;

  BackupRestoreTransport& transport_;
  Device device_;
  std::string appName_;
  std::string key_;
  BackupRestoreManifest manifest_;
  uint8_t pendingChunk_[MAX_BACKUP_CHUNK_BYTES];
  uint8_t zipPrefix_[4];
  size_t pendingLength_ = 0;
  size_t zipPrefixLength_ = 0;
  uint64_t receivedBytes_ = 0;
  uint64_t sentBytes_ = 0;
  bool active_ = false;
  bool restoreAttempted_ = false;
};

}  // namespace sfm
