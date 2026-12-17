#include "backup_metadata_codec.h"

#include <cstring>

namespace sfm {
namespace {

static constexpr size_t MAX_DEVICE_ID_LENGTH = 64;
static constexpr size_t MAX_DEVICE_LABEL_LENGTH = 96;
static constexpr size_t MAX_MODEL_LENGTH = 64;
static constexpr size_t MAX_FIRMWARE_LENGTH = 64;
static constexpr size_t MAX_BACKUP_FILENAME_FIELD_LENGTH =
  MAX_BACKUP_FILENAME_LENGTH;
static constexpr size_t SHA256_HEX_LENGTH = 64;

bool readString(JsonVariantConst value, std::string& output, size_t maxLength,
                bool required = false) {
  if (value.isUnbound()) return !required;
  if (!value.is<const char*>()) return false;
  const char* text = value.as<const char*>();
  if (!text) return false;
  const size_t length = strlen(text);
  if (length > maxLength || (required && !length)) return false;
  output.assign(text, length);
  return true;
}

bool isSha256(const std::string& value) {
  if (value.size() != SHA256_HEX_LENGTH) return false;
  for (char digit : value) {
    if (!((digit >= '0' && digit <= '9') ||
          (digit >= 'a' && digit <= 'f') ||
          (digit >= 'A' && digit <= 'F'))) {
      return false;
    }
  }
  return true;
}

bool hasOnlyKeys(JsonObjectConst object, const char* const* allowed,
                 size_t allowedCount) {
  for (JsonPairConst pair : object) {
    bool found = false;
    for (size_t i = 0; i < allowedCount; ++i) {
      if (pair.key() == allowed[i]) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

bool validJob(const BackupJob& job) {
  if (!job.id || job.deviceId.empty() ||
      job.deviceId.size() > MAX_DEVICE_ID_LENGTH ||
      job.deviceLabel.size() > MAX_DEVICE_LABEL_LENGTH ||
      !isValidBackupFileName(job.fileName) ||
      job.model.size() > MAX_MODEL_LENGTH ||
      job.firmwareVersion.size() > MAX_FIRMWARE_LENGTH ||
      (job.generation != Generation::Auto &&
       job.generation != Generation::Gen1 &&
       job.generation != Generation::Gen2Plus) ||
      static_cast<uint8_t>(job.errorCode) >
        static_cast<uint8_t>(BackupErrorCode::Internal) ||
      !isValidBackupJobLink(job)) {
    return false;
  }
  if (job.timestampKind != BackupTimestampKind::Unknown &&
      job.timestampKind != BackupTimestampKind::UtcEpochSeconds &&
      job.timestampKind != BackupTimestampKind::UptimeMilliseconds) {
    return false;
  }
  if (job.timestampKind == BackupTimestampKind::Unknown &&
      job.timestampValue != 0) {
    return false;
  }
  if (job.timestampKind == BackupTimestampKind::UtcEpochSeconds &&
      job.timestampValue == 0) {
    return false;
  }
  if (job.checksumSha256.empty()) {
    if (job.sizeBytes != 0) return false;
  } else if (!job.sizeBytes || !isSha256(job.checksumSha256)) {
    return false;
  }

  if (job.state == BackupState::Succeeded) {
    return job.errorCode == BackupErrorCode::None &&
      job.sizeBytes > 0 && isSha256(job.checksumSha256);
  }
  if (job.state == BackupState::Failed) {
    return job.errorCode != BackupErrorCode::None &&
      job.errorCode != BackupErrorCode::Cancelled;
  }
  if (job.state == BackupState::Cancelled) {
    return job.errorCode == BackupErrorCode::Cancelled;
  }
  return isActiveBackupState(job.state) &&
    job.errorCode == BackupErrorCode::None;
}

bool readJob(JsonVariantConst item, uint8_t schemaVersion, BackupJob& job) {
  static const char* const fields[] = {
    "id", "deviceId", "deviceLabel", "fileName", "model", "firmwareVersion",
    "generation", "trigger", "updateJobId", "state", "errorCode",
    "timestampKind", "timestampValue", "updatedUptimeMs", "sizeBytes",
    "checksumSha256"
  };
  if (!item.is<JsonObjectConst>() ||
      !hasOnlyKeys(item.as<JsonObjectConst>(), fields,
                   sizeof(fields) / sizeof(fields[0])) ||
      !item["id"].is<uint32_t>() || !item["generation"].is<const char*>() ||
      !item["state"].is<const char*>()) {
    return false;
  }
  const JsonObjectConst object = item.as<JsonObjectConst>();
  const bool legacy = schemaVersion == 0;
  const char* const requiredV1Fields[] = {
    "deviceId", "deviceLabel", "model", "firmwareVersion", "trigger",
    "updateJobId", "errorCode", "timestampKind", "timestampValue",
    "updatedUptimeMs", "sizeBytes", "checksumSha256"
  };
  if (!legacy) {
    for (const char* field : requiredV1Fields) {
      if (object[field].isUnbound()) return false;
    }
    if (schemaVersion >= 2 && object["fileName"].isUnbound()) return false;
  }
  if (!readString(item["deviceId"], job.deviceId, MAX_DEVICE_ID_LENGTH, true) ||
      !readString(item["deviceLabel"], job.deviceLabel,
                  MAX_DEVICE_LABEL_LENGTH) ||
      !readString(item["model"], job.model, MAX_MODEL_LENGTH) ||
      !readString(item["firmwareVersion"], job.firmwareVersion,
                  MAX_FIRMWARE_LENGTH)) {
    return false;
  }
  if (!readString(item["fileName"], job.fileName,
                  MAX_BACKUP_FILENAME_FIELD_LENGTH,
                  schemaVersion >= 2)) {
    return false;
  }
  job.id = item["id"].as<uint32_t>();
  if (!job.id ||
      !parseGeneration(item["generation"].as<const char*>(), job.generation) ||
      !parseBackupState(item["state"].as<const char*>(), job.state)) {
    return false;
  }

  if (!item["trigger"].isUnbound()) {
    if (!item["trigger"].is<const char*>() ||
        !parseBackupTrigger(item["trigger"].as<const char*>(), job.trigger)) {
      return false;
    }
  }
  if (!item["updateJobId"].isUnbound()) {
    if (!item["updateJobId"].is<uint32_t>()) return false;
    job.updateJobId = item["updateJobId"].as<uint32_t>();
  }
  if (!item["errorCode"].isUnbound()) {
    if (!item["errorCode"].is<const char*>() ||
        !parseBackupErrorCode(item["errorCode"].as<const char*>(),
                              job.errorCode)) {
      return false;
    }
  }
  if (!item["timestampKind"].isUnbound()) {
    if (!item["timestampKind"].is<const char*>() ||
        !parseBackupTimestampKind(item["timestampKind"].as<const char*>(),
                                  job.timestampKind)) {
      return false;
    }
  }
  if (!item["timestampValue"].isUnbound()) {
    if (!item["timestampValue"].is<uint64_t>()) return false;
    job.timestampValue = item["timestampValue"].as<uint64_t>();
  }
  if (!item["updatedUptimeMs"].isUnbound()) {
    if (!item["updatedUptimeMs"].is<uint32_t>()) return false;
    job.updatedUptimeMs = item["updatedUptimeMs"].as<uint32_t>();
  }
  if (!item["sizeBytes"].isUnbound()) {
    if (!item["sizeBytes"].is<uint64_t>()) return false;
    job.sizeBytes = item["sizeBytes"].as<uint64_t>();
  }
  if (!readString(item["checksumSha256"], job.checksumSha256,
                  SHA256_HEX_LENGTH)) {
    return false;
  }
  if (job.fileName.empty() && schemaVersion < 2) {
    job.fileName = normalizeBackupFileName("", job.deviceId, job.id);
  }
  if (!validJob(job)) {
    return false;
  }
  return true;
}

}  // namespace

bool decodeBackupJobs(const char* json, size_t length,
                      std::vector<BackupJob>& jobs, uint32_t& nextId,
                      BackupMetadataCodecError& error, bool* migrated) {
  error = BackupMetadataCodecError::None;
  if (migrated) *migrated = false;
  if (!json || !length) {
    error = BackupMetadataCodecError::InvalidJson;
    return false;
  }
  JsonDocument document;
  if (deserializeJson(document, json, length,
                      DeserializationOption::NestingLimit(6))) {
    error = BackupMetadataCodecError::InvalidJson;
    return false;
  }
  if (!document.is<JsonObject>() || !document["jobs"].is<JsonArray>() ||
      !document["nextId"].is<uint32_t>()) {
    error = BackupMetadataCodecError::InvalidDocument;
    return false;
  }
  const JsonObjectConst root = document.as<JsonObjectConst>();
  static const char* const rootFields[] = {
    "schemaVersion", "nextId", "jobs"
  };
  if (!hasOnlyKeys(root, rootFields,
                   sizeof(rootFields) / sizeof(rootFields[0]))) {
    error = BackupMetadataCodecError::InvalidDocument;
    return false;
  }
  uint8_t schemaVersion = 0;
  if (!document["schemaVersion"].isUnbound()) {
    if (!document["schemaVersion"].is<uint8_t>()) {
      error = BackupMetadataCodecError::InvalidDocument;
      return false;
    }
    schemaVersion = document["schemaVersion"].as<uint8_t>();
  }
  if (schemaVersion > BACKUP_METADATA_SCHEMA_VERSION) {
    error = BackupMetadataCodecError::UnsupportedVersion;
    return false;
  }
  const JsonArrayConst array = document["jobs"].as<JsonArrayConst>();
  if (array.size() > MAX_BACKUP_HISTORY) {
    error = BackupMetadataCodecError::TooManyJobs;
    return false;
  }

  std::vector<BackupJob> decoded;
  decoded.reserve(array.size());
  size_t activeCount = 0;
  for (JsonVariantConst item : array) {
    BackupJob job;
    if (!readJob(item, schemaVersion, job)) {
      error = BackupMetadataCodecError::InvalidDocument;
      return false;
    }
    for (const BackupJob& previous : decoded) {
      if (previous.id == job.id) {
        error = BackupMetadataCodecError::InvalidDocument;
        return false;
      }
    }
    if (isActiveBackupState(job.state) && ++activeCount > 1) {
      error = BackupMetadataCodecError::InvalidDocument;
      return false;
    }
    decoded.push_back(job);
  }
  const uint32_t decodedNextId = document["nextId"].as<uint32_t>();
  if (!decodedNextId) {
    error = BackupMetadataCodecError::InvalidDocument;
    return false;
  }
  for (const BackupJob& job : decoded) {
    if (job.id == decodedNextId) {
      error = BackupMetadataCodecError::InvalidDocument;
      return false;
    }
  }
  jobs.swap(decoded);
  nextId = decodedNextId;
  if (migrated) *migrated = schemaVersion < BACKUP_METADATA_SCHEMA_VERSION;
  return true;
}

bool encodeBackupJobs(const std::vector<BackupJob>& jobs, uint32_t nextId,
                      JsonDocument& document) {
  if (jobs.size() > MAX_BACKUP_HISTORY || !nextId) return false;
  document.clear();
  document["schemaVersion"] = BACKUP_METADATA_SCHEMA_VERSION;
  document["nextId"] = nextId;
  JsonArray array = document["jobs"].to<JsonArray>();
  size_t activeCount = 0;
  for (size_t i = 0; i < jobs.size(); ++i) {
    const BackupJob& job = jobs[i];
    if (!validJob(job) ||
        (isActiveBackupState(job.state) && ++activeCount > 1)) {
      return false;
    }
    for (size_t previous = 0; previous < i; ++previous) {
      if (jobs[previous].id == job.id) return false;
    }
    if (job.id == nextId) return false;
    JsonObject item = array.add<JsonObject>();
    item["id"] = job.id;
    item["deviceId"] = job.deviceId;
    item["deviceLabel"] = job.deviceLabel;
    item["fileName"] = job.fileName;
    item["model"] = job.model;
    item["firmwareVersion"] = job.firmwareVersion;
    item["generation"] = generationName(job.generation);
    item["trigger"] = backupTriggerName(job.trigger);
    item["updateJobId"] = job.updateJobId;
    item["state"] = backupStateName(job.state);
    item["errorCode"] = backupErrorCodeName(job.errorCode);
    item["timestampKind"] = backupTimestampKindName(job.timestampKind);
    item["timestampValue"] = job.timestampValue;
    item["updatedUptimeMs"] = job.updatedUptimeMs;
    item["sizeBytes"] = job.sizeBytes;
    item["checksumSha256"] = job.checksumSha256;
  }
  return true;
}

}  // namespace sfm
