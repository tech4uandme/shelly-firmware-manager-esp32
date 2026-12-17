#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <ArduinoJson.h>

#include "backup_model.h"

namespace sfm {

static constexpr uint8_t BACKUP_METADATA_SCHEMA_VERSION = 2;

enum class BackupMetadataCodecError : uint8_t {
  None,
  InvalidJson,
  UnsupportedVersion,
  InvalidDocument,
  TooManyJobs
};

bool decodeBackupJobs(const char* json, size_t length,
                      std::vector<BackupJob>& jobs, uint32_t& nextId,
                      BackupMetadataCodecError& error,
                      bool* migrated = nullptr);
bool encodeBackupJobs(const std::vector<BackupJob>& jobs, uint32_t nextId,
                      JsonDocument& document);

}  // namespace sfm
