#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "device_model.h"

namespace sfm {

static constexpr size_t MAX_BACKUP_HISTORY = 20;
static constexpr size_t MAX_BACKUP_FILENAME_LENGTH = 96;

enum class BackupState : uint8_t {
  Creating,
  Restarting,
  Reconnecting,
  Downloading,
  Validating,
  ReadyForExport,
  Exporting,
  Succeeded,
  Failed,
  Cancelled
};

enum class BackupTrigger : uint8_t {
  Manual,
  BeforeUpdate
};

enum class BackupTimestampKind : uint8_t {
  Unknown,
  UtcEpochSeconds,
  UptimeMilliseconds
};

enum class BackupErrorCode : uint8_t {
  None,
  UnsupportedGeneration,
  UnsupportedModel,
  CompatibilityUnknown,
  DeviceUnreachable,
  AuthenticationRequired,
  ProvisioningUnknown,
  ProvisioningIncomplete,
  MethodUnavailable,
  CreateFailed,
  RestartFailed,
  ReconnectTimeout,
  DownloadFailed,
  EmptyArchive,
  IncompleteTransfer,
  IntegrityCheckFailed,
  ExportInterrupted,
  TransferLimitExceeded,
  Cancelled,
  StorageUnavailable,
  ManagerRestarted,
  Internal
};

enum class BackupCapabilityStatus : uint8_t {
  Supported,
  Unsupported,
  Unknown,
  Unreachable,
  AuthenticationRequired
};

enum class BackupCapabilityReason : uint8_t {
  None,
  GenerationUnknown,
  Gen1Unsupported,
  DocumentedModelExclusion,
  ModelFirmwareUnvalidated,
  DeviceUnreachable,
  DeviceAuthenticationRequired,
  ProvisioningUnknown,
  ProvisioningIncomplete,
  MethodUnknown,
  MethodUnavailable
};

enum class BackupProvisioningState : uint8_t {
  Unknown,
  Pending,
  Confirmed,
  Complete,
  Locked
};

enum class BackupMethodAvailability : uint8_t {
  Unknown,
  Available,
  Unavailable
};

struct BackupCapabilityInput {
  Generation generation = Generation::Auto;
  bool modelFirmwareValidated = false;
  bool documentedModelExclusion = false;
  bool reachable = false;
  bool deviceAuthenticationRequired = false;
  bool deviceAuthenticationSupported = false;
  BackupProvisioningState provisioning = BackupProvisioningState::Unknown;
  BackupMethodAvailability downloadMethod = BackupMethodAvailability::Unknown;
};

struct BackupCapabilityResult {
  BackupCapabilityStatus status = BackupCapabilityStatus::Unknown;
  BackupCapabilityReason reason = BackupCapabilityReason::GenerationUnknown;
};

struct BackupJob {
  uint32_t id = 0;
  std::string deviceId;
  std::string deviceLabel;
  std::string fileName;
  std::string model;
  std::string firmwareVersion;
  Generation generation = Generation::Auto;
  BackupTrigger trigger = BackupTrigger::Manual;
  uint32_t updateJobId = 0;
  BackupState state = BackupState::Creating;
  BackupErrorCode errorCode = BackupErrorCode::None;
  BackupTimestampKind timestampKind = BackupTimestampKind::Unknown;
  uint64_t timestampValue = 0;
  uint32_t updatedUptimeMs = 0;
  uint64_t sizeBytes = 0;
  std::string checksumSha256;
};

const char* backupStateName(BackupState state);
bool parseBackupState(const char* value, BackupState& state);
const char* backupTriggerName(BackupTrigger trigger);
bool parseBackupTrigger(const char* value, BackupTrigger& trigger);
const char* backupTimestampKindName(BackupTimestampKind kind);
bool parseBackupTimestampKind(const char* value, BackupTimestampKind& kind);
const char* backupErrorCodeName(BackupErrorCode errorCode);
bool parseBackupErrorCode(const char* value, BackupErrorCode& errorCode);
const char* backupCapabilityStatusName(BackupCapabilityStatus status);
const char* backupCapabilityReasonName(BackupCapabilityReason reason);

BackupCapabilityResult evaluateBackupCapability(const BackupCapabilityInput& input);
// Device-type eligibility without touching the device. Live checks
// (reachability, authentication, provisioning and method availability) are
// still performed by the transport inspection before a backup starts.
BackupCapabilityResult evaluateBackupDeviceType(const BackupCapabilityInput& input);
bool isValidBackupJobLink(const BackupJob& job);
std::string normalizeBackupFileName(const std::string& requested,
                                   const std::string& stableDeviceId,
                                   uint32_t backupId);
bool isValidBackupFileName(const std::string& fileName);
bool isActiveBackupState(BackupState state);
bool canTransitionBackup(BackupState from, BackupState to);
bool transitionBackup(BackupJob& job, BackupState to, BackupErrorCode errorCode,
                      uint32_t nowMs);
void recoverInterruptedBackupJobs(BackupJob* jobs, size_t count, uint32_t nowMs);

}  // namespace sfm
