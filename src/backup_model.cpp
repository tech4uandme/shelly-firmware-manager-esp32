#include "backup_model.h"

namespace sfm {
namespace {

bool hasZipSuffix(const std::string& value) {
  if (value.size() < 4) return false;
  const size_t suffix = value.size() - 4;
  return value[suffix] == '.' &&
    (value[suffix + 1] == 'z' || value[suffix + 1] == 'Z') &&
    (value[suffix + 2] == 'i' || value[suffix + 2] == 'I') &&
    (value[suffix + 3] == 'p' || value[suffix + 3] == 'P');
}

bool isPortableFileNameCharacter(char value) {
  return (value >= 'a' && value <= 'z') ||
    (value >= 'A' && value <= 'Z') ||
    (value >= '0' && value <= '9') ||
    value == '.' || value == '_' || value == '-';
}

bool isWhitespace(char value) {
  return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

std::string sanitizeFileNameStem(const std::string& value, size_t maxLength) {
  std::string stem;
  stem.reserve(value.size() < maxLength ? value.size() : maxLength);
  bool previousSeparator = false;
  for (unsigned char character : value) {
    const char safe = isPortableFileNameCharacter(
      static_cast<char>(character))
        ? static_cast<char>(character) : '-';
    if (safe == '-') {
      if (previousSeparator) continue;
      previousSeparator = true;
    } else {
      previousSeparator = false;
    }
    stem.push_back(safe);
  }
  while (!stem.empty() && (stem.front() == '.' || stem.front() == '-'))
    stem.erase(stem.begin());
  while (!stem.empty() && (stem.back() == '.' || stem.back() == '-'))
    stem.pop_back();
  if (stem.size() > maxLength) stem.resize(maxLength);
  while (!stem.empty() && (stem.back() == '.' || stem.back() == '-'))
    stem.pop_back();
  return stem;
}

std::string fallbackBackupFileName(const std::string& stableDeviceId,
                                   uint32_t backupId) {
  const std::string tail = "-backup-" + std::to_string(backupId) + ".zip";
  const size_t deviceLength = MAX_BACKUP_FILENAME_LENGTH - 7 - tail.size();
  std::string device = sanitizeFileNameStem(stableDeviceId, deviceLength);
  if (device.empty()) device = "device";
  return "shelly-" + device + tail;
}

}  // namespace

const char* backupStateName(BackupState state) {
  switch (state) {
    case BackupState::Creating: return "creating";
    case BackupState::Restarting: return "restarting";
    case BackupState::Reconnecting: return "reconnecting";
    case BackupState::Downloading: return "downloading";
    case BackupState::Validating: return "validating";
    case BackupState::ReadyForExport: return "ready_for_export";
    case BackupState::Exporting: return "exporting";
    case BackupState::Succeeded: return "succeeded";
    case BackupState::Failed: return "failed";
    case BackupState::Cancelled: return "cancelled";
    default: return "failed";
  }
}

bool parseBackupState(const char* value, BackupState& state) {
  if (!value) return false;
  if (std::string(value) == "creating") state = BackupState::Creating;
  else if (std::string(value) == "restarting") state = BackupState::Restarting;
  else if (std::string(value) == "reconnecting") state = BackupState::Reconnecting;
  else if (std::string(value) == "downloading") state = BackupState::Downloading;
  else if (std::string(value) == "validating") state = BackupState::Validating;
  else if (std::string(value) == "ready_for_export") state = BackupState::ReadyForExport;
  else if (std::string(value) == "exporting") state = BackupState::Exporting;
  else if (std::string(value) == "succeeded") state = BackupState::Succeeded;
  else if (std::string(value) == "failed") state = BackupState::Failed;
  else if (std::string(value) == "cancelled") state = BackupState::Cancelled;
  else return false;
  return true;
}

const char* backupTriggerName(BackupTrigger trigger) {
  switch (trigger) {
    case BackupTrigger::Manual: return "manual";
    case BackupTrigger::BeforeUpdate: return "before_update";
    default: return "manual";
  }
}

bool parseBackupTrigger(const char* value, BackupTrigger& trigger) {
  if (!value) return false;
  if (std::string(value) == "manual") trigger = BackupTrigger::Manual;
  else if (std::string(value) == "before_update") trigger = BackupTrigger::BeforeUpdate;
  else return false;
  return true;
}

const char* backupTimestampKindName(BackupTimestampKind kind) {
  switch (kind) {
    case BackupTimestampKind::UtcEpochSeconds: return "utc_epoch_seconds";
    case BackupTimestampKind::UptimeMilliseconds: return "uptime_milliseconds";
    default: return "unknown";
  }
}

bool parseBackupTimestampKind(const char* value, BackupTimestampKind& kind) {
  if (!value) return false;
  if (std::string(value) == "unknown") kind = BackupTimestampKind::Unknown;
  else if (std::string(value) == "utc_epoch_seconds")
    kind = BackupTimestampKind::UtcEpochSeconds;
  else if (std::string(value) == "uptime_milliseconds")
    kind = BackupTimestampKind::UptimeMilliseconds;
  else return false;
  return true;
}

const char* backupErrorCodeName(BackupErrorCode errorCode) {
  switch (errorCode) {
    case BackupErrorCode::UnsupportedGeneration: return "unsupported_generation";
    case BackupErrorCode::UnsupportedModel: return "unsupported_model";
    case BackupErrorCode::CompatibilityUnknown: return "compatibility_unknown";
    case BackupErrorCode::DeviceUnreachable: return "device_unreachable";
    case BackupErrorCode::AuthenticationRequired: return "authentication_required";
    case BackupErrorCode::ProvisioningUnknown: return "provisioning_unknown";
    case BackupErrorCode::ProvisioningIncomplete: return "provisioning_incomplete";
    case BackupErrorCode::MethodUnavailable: return "method_unavailable";
    case BackupErrorCode::CreateFailed: return "create_failed";
    case BackupErrorCode::RestartFailed: return "restart_failed";
    case BackupErrorCode::ReconnectTimeout: return "reconnect_timeout";
    case BackupErrorCode::DownloadFailed: return "download_failed";
    case BackupErrorCode::EmptyArchive: return "empty_archive";
    case BackupErrorCode::IncompleteTransfer: return "incomplete_transfer";
    case BackupErrorCode::IntegrityCheckFailed: return "integrity_check_failed";
    case BackupErrorCode::ExportInterrupted: return "export_interrupted";
    case BackupErrorCode::TransferLimitExceeded: return "transfer_limit_exceeded";
    case BackupErrorCode::Cancelled: return "cancelled";
    case BackupErrorCode::StorageUnavailable: return "storage_unavailable";
    case BackupErrorCode::ManagerRestarted: return "manager_restarted";
    case BackupErrorCode::Internal: return "internal";
    default: return "none";
  }
}

bool parseBackupErrorCode(const char* value, BackupErrorCode& errorCode) {
  if (!value) return false;
  for (uint8_t code = 0; code <= static_cast<uint8_t>(BackupErrorCode::Internal); ++code) {
    const BackupErrorCode candidate = static_cast<BackupErrorCode>(code);
    if (std::string(value) == backupErrorCodeName(candidate)) {
      errorCode = candidate;
      return true;
    }
  }
  return false;
}

const char* backupCapabilityStatusName(BackupCapabilityStatus status) {
  switch (status) {
    case BackupCapabilityStatus::Supported: return "supported";
    case BackupCapabilityStatus::Unsupported: return "unsupported";
    case BackupCapabilityStatus::Unreachable: return "unreachable";
    case BackupCapabilityStatus::AuthenticationRequired: return "authentication_required";
    default: return "unknown";
  }
}

const char* backupCapabilityReasonName(BackupCapabilityReason reason) {
  switch (reason) {
    case BackupCapabilityReason::None: return "none";
    case BackupCapabilityReason::GenerationUnknown: return "generation_unknown";
    case BackupCapabilityReason::Gen1Unsupported: return "gen1_unsupported";
    case BackupCapabilityReason::DocumentedModelExclusion: return "documented_model_exclusion";
    case BackupCapabilityReason::ModelFirmwareUnvalidated: return "model_firmware_unvalidated";
    case BackupCapabilityReason::DeviceUnreachable: return "device_unreachable";
    case BackupCapabilityReason::DeviceAuthenticationRequired:
      return "device_authentication_required";
    case BackupCapabilityReason::ProvisioningUnknown: return "provisioning_unknown";
    case BackupCapabilityReason::ProvisioningIncomplete: return "provisioning_incomplete";
    case BackupCapabilityReason::MethodUnknown: return "method_unknown";
    case BackupCapabilityReason::MethodUnavailable: return "method_unavailable";
    default: return "generation_unknown";
  }
}

BackupCapabilityResult evaluateBackupCapability(const BackupCapabilityInput& input) {
  if (input.generation == Generation::Gen1) {
    return {BackupCapabilityStatus::Unsupported, BackupCapabilityReason::Gen1Unsupported};
  }
  if (input.generation == Generation::Auto) {
    return {BackupCapabilityStatus::Unknown, BackupCapabilityReason::GenerationUnknown};
  }
  if (input.documentedModelExclusion) {
    return {BackupCapabilityStatus::Unsupported,
            BackupCapabilityReason::DocumentedModelExclusion};
  }
  if (!input.reachable) {
    return {BackupCapabilityStatus::Unreachable, BackupCapabilityReason::DeviceUnreachable};
  }
  if (input.deviceAuthenticationRequired && !input.deviceAuthenticationSupported) {
    return {BackupCapabilityStatus::AuthenticationRequired,
            BackupCapabilityReason::DeviceAuthenticationRequired};
  }
  if (input.provisioning == BackupProvisioningState::Unknown) {
    return {BackupCapabilityStatus::Unknown, BackupCapabilityReason::ProvisioningUnknown};
  }
  if (input.provisioning == BackupProvisioningState::Pending ||
      input.provisioning == BackupProvisioningState::Confirmed) {
    return {BackupCapabilityStatus::Unsupported,
            BackupCapabilityReason::ProvisioningIncomplete};
  }
  if (input.downloadMethod == BackupMethodAvailability::Unknown) {
    return {BackupCapabilityStatus::Unknown, BackupCapabilityReason::MethodUnknown};
  }
  if (input.downloadMethod == BackupMethodAvailability::Unavailable) {
    return {BackupCapabilityStatus::Unsupported, BackupCapabilityReason::MethodUnavailable};
  }
  if (!input.modelFirmwareValidated) {
    return {BackupCapabilityStatus::Unknown,
            BackupCapabilityReason::ModelFirmwareUnvalidated};
  }
  return {BackupCapabilityStatus::Supported, BackupCapabilityReason::None};
}

BackupCapabilityResult evaluateBackupDeviceType(const BackupCapabilityInput& input) {
  if (input.generation == Generation::Gen1) {
    return {BackupCapabilityStatus::Unsupported, BackupCapabilityReason::Gen1Unsupported};
  }
  if (input.generation == Generation::Auto) {
    return {BackupCapabilityStatus::Unknown, BackupCapabilityReason::GenerationUnknown};
  }
  if (input.documentedModelExclusion) {
    return {BackupCapabilityStatus::Unsupported,
            BackupCapabilityReason::DocumentedModelExclusion};
  }
  if (!input.modelFirmwareValidated) {
    return {BackupCapabilityStatus::Unknown,
            BackupCapabilityReason::ModelFirmwareUnvalidated};
  }
  return {BackupCapabilityStatus::Supported, BackupCapabilityReason::None};
}

bool isValidBackupJobLink(const BackupJob& job) {
  if (job.trigger == BackupTrigger::Manual) return job.updateJobId == 0;
  if (job.trigger == BackupTrigger::BeforeUpdate) return job.updateJobId != 0;
  return false;
}

std::string normalizeBackupFileName(const std::string& requested,
                                    const std::string& stableDeviceId,
                                    uint32_t backupId) {
  std::string base = requested;
  while (!base.empty() && isWhitespace(base.front())) base.erase(base.begin());
  while (!base.empty() && isWhitespace(base.back())) base.pop_back();
  while (hasZipSuffix(base)) base.resize(base.size() - 4);
  std::string stem = sanitizeFileNameStem(
    base, MAX_BACKUP_FILENAME_LENGTH - 4);
  while (hasZipSuffix(stem)) stem.resize(stem.size() - 4);
  while (!stem.empty() && (stem.back() == '.' || stem.back() == '-'))
    stem.pop_back();
  if (stem.empty())
    return fallbackBackupFileName(stableDeviceId, backupId);

  if (stem.size() > MAX_BACKUP_FILENAME_LENGTH - 4)
    stem.resize(MAX_BACKUP_FILENAME_LENGTH - 4);
  while (!stem.empty() && (stem.back() == '.' || stem.back() == '-'))
    stem.pop_back();
  if (stem.empty())
    return fallbackBackupFileName(stableDeviceId, backupId);
  return stem + ".zip";
}

bool isValidBackupFileName(const std::string& fileName) {
  if (fileName.size() < 5 ||
      fileName.size() > MAX_BACKUP_FILENAME_LENGTH ||
      fileName.compare(fileName.size() - 4, 4, ".zip") != 0 ||
      hasZipSuffix(fileName.substr(0, fileName.size() - 4)) ||
      fileName.front() == '.' || fileName.front() == '-' ||
      fileName[fileName.size() - 5] == '.' ||
      fileName[fileName.size() - 5] == '-') {
    return false;
  }
  for (char character : fileName) {
    if (!isPortableFileNameCharacter(character)) return false;
  }
  return true;
}

bool isActiveBackupState(BackupState state) {
  return state == BackupState::Creating || state == BackupState::Restarting ||
    state == BackupState::Reconnecting || state == BackupState::Downloading ||
    state == BackupState::Validating || state == BackupState::ReadyForExport ||
    state == BackupState::Exporting;
}

bool canTransitionBackup(BackupState from, BackupState to) {
  if (to == BackupState::Failed || to == BackupState::Cancelled)
    return isActiveBackupState(from);
  switch (from) {
    case BackupState::Creating: return to == BackupState::Restarting;
    case BackupState::Restarting: return to == BackupState::Reconnecting;
    case BackupState::Reconnecting: return to == BackupState::Downloading;
    case BackupState::Downloading: return to == BackupState::Validating;
    case BackupState::Validating: return to == BackupState::ReadyForExport;
    case BackupState::ReadyForExport: return to == BackupState::Exporting;
    case BackupState::Exporting: return to == BackupState::Succeeded;
    default: return false;
  }
}

bool transitionBackup(BackupJob& job, BackupState to, BackupErrorCode errorCode,
                      uint32_t nowMs) {
  if (!canTransitionBackup(job.state, to)) return false;
  if (to == BackupState::Failed &&
      (errorCode == BackupErrorCode::None || errorCode == BackupErrorCode::Cancelled))
    return false;
  if (to == BackupState::Cancelled) errorCode = BackupErrorCode::Cancelled;
  else if (to != BackupState::Failed && errorCode != BackupErrorCode::None) return false;
  job.state = to;
  job.errorCode = errorCode;
  job.updatedUptimeMs = nowMs;
  return true;
}

void recoverInterruptedBackupJobs(BackupJob* jobs, size_t count, uint32_t nowMs) {
  if (!jobs) return;
  for (size_t i = 0; i < count; ++i) {
    if (isActiveBackupState(jobs[i].state)) {
      jobs[i].state = BackupState::Failed;
      jobs[i].errorCode = BackupErrorCode::ManagerRestarted;
      jobs[i].updatedUptimeMs = nowMs;
    }
  }
}

}  // namespace sfm
