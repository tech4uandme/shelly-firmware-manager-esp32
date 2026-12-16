#pragma once

#include "backup_service.h"

namespace sfm {

class ShellyBackupHttpTransport : public BackupTransport {
 public:
  explicit ShellyBackupHttpTransport(
    const BackupCapabilityInput& validationPolicy);

  BackupErrorCode inspect(const Device& device,
                          BackupCapabilityInput& capability,
                          uint32_t timeoutMs) override;
  BackupErrorCode createBackup(const Device& device,
                               uint32_t timeoutMs) override;
  BackupErrorCode restartDevice(const Device& device,
                                uint32_t timeoutMs) override;
  BackupErrorCode waitForReconnect(const Device& device, uint32_t timeoutMs,
                                   BackupCancelledCallback cancelled,
                                   void* context) override;
  BackupErrorCode downloadChunk(const Device& device, uint64_t offset,
                                size_t length, BackupDownloadChunk& chunk,
                                uint32_t timeoutMs) override;

 private:
  BackupCapabilityInput validationPolicy_;
  uint32_t nextRequestId_ = 1;

  BackupErrorCode postRpc(const Device& device, const std::string& payload,
                          uint32_t timeoutMs, std::string& response);
};

}  // namespace sfm
