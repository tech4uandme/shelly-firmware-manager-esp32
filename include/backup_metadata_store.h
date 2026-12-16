#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "backup_model.h"

namespace sfm {

static constexpr size_t MAX_BACKUP_METADATA_STORE_SIZE = 16384;

enum class BackupMetadataStoreError : uint8_t {
  None,
  StorageUnavailable,
  InvalidData,
  UnsupportedVersion,
  CapacityExceeded,
  WriteFailed,
  IncompleteWrite,
  RecoveryFailed
};

class BackupMetadataFileSystem {
 public:
  virtual ~BackupMetadataFileSystem() = default;
  virtual bool mount() = 0;
  virtual bool exists(const char* path) = 0;
  virtual bool readFile(const char* path, std::string& contents,
                        size_t maxBytes) = 0;
  virtual bool writeFile(const char* path, const char* contents, size_t length,
                         size_t& bytesWritten) = 0;
  virtual bool remove(const char* path) = 0;
  virtual bool rename(const char* from, const char* to) = 0;
};

class BackupMetadataStore {
 public:
  explicit BackupMetadataStore(BackupMetadataFileSystem& fileSystem);

  bool load(std::vector<BackupJob>& jobs, uint32_t& nextId,
            uint32_t nowMs, BackupMetadataStoreError& error);
  bool save(const std::vector<BackupJob>& jobs, uint32_t nextId,
            BackupMetadataStoreError& error);

 private:
  BackupMetadataFileSystem& fileSystem_;
};

}  // namespace sfm
