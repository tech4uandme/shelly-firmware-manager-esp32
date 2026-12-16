#include "backup_metadata_store.h"

#include <ArduinoJson.h>

#include "backup_metadata_codec.h"

namespace sfm {
namespace {

static constexpr char STORE_PATH[] = "/backups.json";
static constexpr char BACKUP_PATH[] = "/backups.json.bak";
static constexpr char TEMP_PATH[] = "/backups.json.tmp";

bool decodeFile(BackupMetadataFileSystem& fileSystem, const char* path,
                std::vector<BackupJob>& jobs, uint32_t& nextId,
                BackupMetadataStoreError& error, bool& migrated) {
  std::string contents;
  if (!fileSystem.readFile(path, contents, MAX_BACKUP_METADATA_STORE_SIZE)) {
    error = BackupMetadataStoreError::InvalidData;
    return false;
  }
  BackupMetadataCodecError codecError = BackupMetadataCodecError::None;
  if (!decodeBackupJobs(contents.c_str(), contents.size(), jobs, nextId,
                        codecError, &migrated)) {
    error = codecError == BackupMetadataCodecError::UnsupportedVersion
      ? BackupMetadataStoreError::UnsupportedVersion
      : codecError == BackupMetadataCodecError::TooManyJobs
        ? BackupMetadataStoreError::CapacityExceeded
        : BackupMetadataStoreError::InvalidData;
    return false;
  }
  return true;
}

}  // namespace

BackupMetadataStore::BackupMetadataStore(
  BackupMetadataFileSystem& fileSystem)
  : fileSystem_(fileSystem) {}

bool BackupMetadataStore::load(std::vector<BackupJob>& jobs, uint32_t& nextId,
                               uint32_t nowMs,
                               BackupMetadataStoreError& error) {
  error = BackupMetadataStoreError::None;
  if (!fileSystem_.mount()) {
    error = BackupMetadataStoreError::StorageUnavailable;
    return false;
  }

  std::vector<BackupJob> loadedJobs;
  uint32_t loadedNextId = 1;
  bool loaded = false;
  bool migrated = false;
  if (fileSystem_.exists(STORE_PATH)) {
    loaded = decodeFile(fileSystem_, STORE_PATH, loadedJobs, loadedNextId,
                        error, migrated);
    if (!loaded && !fileSystem_.exists(BACKUP_PATH)) return false;
  }
  if (!loaded && fileSystem_.exists(BACKUP_PATH)) {
    std::vector<BackupJob> backupJobs;
    uint32_t backupNextId = 1;
    bool backupMigrated = false;
    BackupMetadataStoreError backupError = BackupMetadataStoreError::None;
    if (!decodeFile(fileSystem_, BACKUP_PATH, backupJobs, backupNextId,
                    backupError, backupMigrated)) {
      error = backupError;
      return false;
    }
    if (fileSystem_.exists(STORE_PATH) &&
        !fileSystem_.remove(STORE_PATH)) {
      error = BackupMetadataStoreError::RecoveryFailed;
      return false;
    }
    if (!fileSystem_.rename(BACKUP_PATH, STORE_PATH)) {
      error = BackupMetadataStoreError::RecoveryFailed;
      return false;
    }
    loadedJobs.swap(backupJobs);
    loadedNextId = backupNextId;
    migrated = backupMigrated;
    loaded = true;
  }
  if (!loaded && !fileSystem_.exists(STORE_PATH) &&
      !fileSystem_.exists(BACKUP_PATH)) {
    loadedJobs.clear();
    loadedNextId = 1;
    error = BackupMetadataStoreError::None;
  } else if (!loaded) {
    if (error == BackupMetadataStoreError::None) {
      error = BackupMetadataStoreError::InvalidData;
    }
    return false;
  }

  bool shouldPersist = migrated;
  for (const BackupJob& job : loadedJobs) {
    if (isActiveBackupState(job.state)) {
      shouldPersist = true;
      break;
    }
  }
  if (shouldPersist) {
    recoverInterruptedBackupJobs(loadedJobs.data(), loadedJobs.size(), nowMs);
    if (!save(loadedJobs, loadedNextId, error)) return false;
  }

  jobs.swap(loadedJobs);
  nextId = loadedNextId;
  error = BackupMetadataStoreError::None;
  return true;
}

bool BackupMetadataStore::save(const std::vector<BackupJob>& jobs,
                               uint32_t nextId,
                               BackupMetadataStoreError& error) {
  error = BackupMetadataStoreError::None;
  if (jobs.size() > MAX_BACKUP_HISTORY) {
    error = BackupMetadataStoreError::CapacityExceeded;
    return false;
  }
  if (!fileSystem_.mount()) {
    error = BackupMetadataStoreError::StorageUnavailable;
    return false;
  }

  JsonDocument document;
  if (!encodeBackupJobs(jobs, nextId, document)) {
    error = BackupMetadataStoreError::InvalidData;
    return false;
  }
  const size_t expected = measureJson(document);
  if (expected > MAX_BACKUP_METADATA_STORE_SIZE) {
    error = BackupMetadataStoreError::CapacityExceeded;
    return false;
  }
  std::vector<char> encoded(expected + 1);
  const size_t serialized = serializeJson(document, encoded.data(),
                                           encoded.size());
  if (serialized != expected) {
    error = BackupMetadataStoreError::WriteFailed;
    return false;
  }

  if (fileSystem_.exists(TEMP_PATH) && !fileSystem_.remove(TEMP_PATH)) {
    error = BackupMetadataStoreError::WriteFailed;
    return false;
  }
  size_t bytesWritten = 0;
  if (!fileSystem_.writeFile(TEMP_PATH, encoded.data(), expected,
                             bytesWritten)) {
    fileSystem_.remove(TEMP_PATH);
    error = BackupMetadataStoreError::WriteFailed;
    return false;
  }
  if (bytesWritten != expected) {
    fileSystem_.remove(TEMP_PATH);
    error = BackupMetadataStoreError::IncompleteWrite;
    return false;
  }

  const bool hadOriginal = fileSystem_.exists(STORE_PATH);
  if (hadOriginal) {
    if (fileSystem_.exists(BACKUP_PATH) &&
        !fileSystem_.remove(BACKUP_PATH)) {
      fileSystem_.remove(TEMP_PATH);
      error = BackupMetadataStoreError::WriteFailed;
      return false;
    }
    if (!fileSystem_.rename(STORE_PATH, BACKUP_PATH)) {
      fileSystem_.remove(TEMP_PATH);
      error = BackupMetadataStoreError::WriteFailed;
      return false;
    }
  }
  if (!fileSystem_.rename(TEMP_PATH, STORE_PATH)) {
    fileSystem_.remove(TEMP_PATH);
    if (hadOriginal && !fileSystem_.rename(BACKUP_PATH, STORE_PATH)) {
      error = BackupMetadataStoreError::RecoveryFailed;
      return false;
    }
    error = BackupMetadataStoreError::WriteFailed;
    return false;
  }
  if (hadOriginal) fileSystem_.remove(BACKUP_PATH);
  return true;
}

}  // namespace sfm
