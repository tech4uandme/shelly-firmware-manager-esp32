#pragma once

#include "backup_service.h"
#include "backup_restore_service.h"

namespace sfm {

class ShellyBackupHttpTransport : public BackupTransport,
                                  public BackupRestoreTransport {
 public:
  explicit ShellyBackupHttpTransport(
    const BackupCapabilityInput& validationPolicy);

  BackupErrorCode inspect(const Device& device,
                          BackupCapabilityInput& capability,
                          uint32_t timeoutMs) override;
  BackupErrorCode inspectRestoreTarget(const Device& device,
                                      std::string& appName,
                                      uint32_t timeoutMs) override;
  BackupErrorCode createBackup(const Device& device,
                               bool encrypted,
                               std::string& encryptionKey,
                               uint32_t timeoutMs) override;
  BackupErrorCode restartDevice(const Device& device,
                                uint32_t timeoutMs) override;
  BackupErrorCode waitForReconnect(const Device& device, uint32_t timeoutMs,
                                   BackupCancelledCallback cancelled,
                                   void* context) override;
  BackupErrorCode downloadChunk(const Device& device, uint64_t offset,
                                size_t length, BackupDownloadChunk& chunk,
                                uint32_t timeoutMs) override;
  BackupErrorCode uploadRestoreChunk(
    const Device& device, uint64_t offset, const uint8_t* bytes,
    size_t length, bool finalChunk, BackupRestoreManifest* manifest,
    uint32_t timeoutMs) override;
  BackupErrorCode restoreBackup(const Device& device, const std::string& key,
                                uint32_t timeoutMs) override;

 private:
  BackupCapabilityInput validationPolicy_;
  uint32_t nextRequestId_ = 1;

  BackupErrorCode postRpc(const Device& device, const std::string& payload,
                          uint32_t timeoutMs, std::string& response,
                          bool sensitivePayload = false);
};

}  // namespace sfm
