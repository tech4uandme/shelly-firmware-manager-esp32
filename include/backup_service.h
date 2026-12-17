#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "backup_model.h"
#include "device_model.h"
#include "backup_transport.h"

namespace sfm {

typedef bool (*BackupCancelledCallback)(void* context);
typedef uint32_t (*BackupClockCallback)(void* context);

class BackupTransport {
 public:
  virtual ~BackupTransport() {}
  // Authentication support is true only when this transport can authenticate
  // to this device with device-specific credentials, never manager credentials.
  virtual BackupErrorCode inspect(const Device& device,
                                  BackupCapabilityInput& capability,
                                  uint32_t timeoutMs) = 0;
  virtual BackupErrorCode createBackup(const Device& device,
                                       bool encrypted,
                                       std::string& encryptionKey,
                                       uint32_t timeoutMs) = 0;
  virtual BackupErrorCode restartDevice(const Device& device,
                                        uint32_t timeoutMs) = 0;
  virtual BackupErrorCode waitForReconnect(const Device& device,
                                           uint32_t timeoutMs,
                                           BackupCancelledCallback cancelled,
                                           void* context) = 0;
  virtual BackupErrorCode downloadChunk(const Device& device, uint64_t offset,
                                        size_t length,
                                        BackupDownloadChunk& chunk,
                                        uint32_t timeoutMs) = 0;
};

class BackupArchiveSink {
 public:
  virtual ~BackupArchiveSink() {}
  virtual void setEncryptionKey(const std::string& encryptionKey) {
    (void)encryptionKey;
  }
  virtual bool write(const uint8_t* bytes, size_t length) = 0;
  virtual void abort() = 0;
};

class BackupDigest {
 public:
  virtual ~BackupDigest() {}
  virtual void reset() = 0;
  virtual bool update(const uint8_t* bytes, size_t length) = 0;
  virtual bool finish(std::string& sha256Hex) = 0;
};

struct BackupServiceOptions {
  size_t maxArchiveBytes = 0;
  size_t chunkBytes = 0;
  uint32_t timeoutMs = 0;
  bool restartConfirmed = false;
  bool encrypted = false;
  BackupCancelledCallback cancelled = nullptr;
  BackupClockCallback clock = nullptr;
  void* callbackContext = nullptr;
};

BackupErrorCode runManualBackup(const Device& device,
                                const BackupServiceOptions& options,
                                BackupTransport& transport,
                                BackupArchiveSink& sink,
                                BackupDigest& digest,
                                BackupJob& job);

}  // namespace sfm
