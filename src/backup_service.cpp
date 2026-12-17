#include "backup_service.h"

#include <algorithm>

namespace sfm {
namespace {

bool isHexDigest(const std::string& digest) {
  if (digest.size() != 64) return false;
  for (const char value : digest) {
    if (!((value >= '0' && value <= '9') ||
          (value >= 'a' && value <= 'f') ||
          (value >= 'A' && value <= 'F'))) {
      return false;
    }
  }
  return true;
}

BackupErrorCode capabilityError(BackupCapabilityResult capability) {
  switch (capability.status) {
    case BackupCapabilityStatus::AuthenticationRequired:
      return BackupErrorCode::AuthenticationRequired;
    case BackupCapabilityStatus::Unreachable:
      return BackupErrorCode::DeviceUnreachable;
    case BackupCapabilityStatus::Unsupported:
      if (capability.reason == BackupCapabilityReason::Gen1Unsupported)
        return BackupErrorCode::UnsupportedGeneration;
      if (capability.reason == BackupCapabilityReason::MethodUnavailable)
        return BackupErrorCode::MethodUnavailable;
      return BackupErrorCode::UnsupportedModel;
    default:
      return BackupErrorCode::CompatibilityUnknown;
  }
}

}  // namespace

BackupErrorCode runManualBackup(const Device& device,
                                const BackupServiceOptions& options,
                                BackupTransport& transport,
                                BackupArchiveSink& sink,
                                BackupDigest& digest,
                                BackupJob& job) {
  if (job.state != BackupState::Creating || job.trigger != BackupTrigger::Manual ||
      !isValidBackupJobLink(job) || !options.restartConfirmed) {
    return BackupErrorCode::Internal;
  }
  if (options.maxArchiveBytes == 0 || options.chunkBytes == 0 ||
      options.chunkBytes > MAX_BACKUP_CHUNK_BYTES || options.timeoutMs == 0 ||
      !options.clock) {
    transitionBackup(job, BackupState::Failed, BackupErrorCode::TransferLimitExceeded,
                     options.clock ? options.clock(options.callbackContext)
                                   : job.updatedUptimeMs);
    return BackupErrorCode::TransferLimitExceeded;
  }
  const uint32_t startedAt = options.clock(options.callbackContext);
  std::string encryptionKey;
  const auto remainingTimeout = [&]() -> uint32_t {
    const uint32_t elapsed = options.clock(options.callbackContext) - startedAt;
    return elapsed >= options.timeoutMs ? 0 : options.timeoutMs - elapsed;
  };
  const auto cancelled = [&]() -> bool {
    return options.cancelled &&
      options.cancelled(options.callbackContext);
  };
  const auto fail = [&](BackupErrorCode error) -> BackupErrorCode {
    std::fill(encryptionKey.begin(), encryptionKey.end(), '\0');
    encryptionKey.clear();
    sink.abort();
    if (error == BackupErrorCode::Cancelled) {
      transitionBackup(job, BackupState::Cancelled, error,
                       options.clock(options.callbackContext));
    } else {
      transitionBackup(job, BackupState::Failed, error,
                       options.clock(options.callbackContext));
    }
    return error;
  };

  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  BackupCapabilityInput capabilityInput;
  uint32_t timeout = remainingTimeout();
  if (timeout == 0) return fail(BackupErrorCode::DeviceUnreachable);
  BackupErrorCode error = transport.inspect(device, capabilityInput, timeout);
  if (error != BackupErrorCode::None) return fail(error);
  if (remainingTimeout() == 0) return fail(BackupErrorCode::DeviceUnreachable);
  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  const BackupCapabilityResult capability =
    evaluateBackupCapability(capabilityInput);
  if (capability.status != BackupCapabilityStatus::Supported)
    return fail(capabilityError(capability));
  timeout = remainingTimeout();
  if (timeout == 0) return fail(BackupErrorCode::DeviceUnreachable);
  error = transport.createBackup(device, options.encrypted, encryptionKey,
                                 timeout);
  if (error != BackupErrorCode::None) return fail(error);
  if (options.encrypted) {
    if (encryptionKey.empty()) return fail(BackupErrorCode::CreateFailed);
    sink.setEncryptionKey(encryptionKey);
    std::fill(encryptionKey.begin(), encryptionKey.end(), '\0');
    encryptionKey.clear();
  }
  if (remainingTimeout() == 0) return fail(BackupErrorCode::DeviceUnreachable);
  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  if (!transitionBackup(job, BackupState::Restarting, BackupErrorCode::None,
                        options.clock(options.callbackContext))) {
    return fail(BackupErrorCode::Internal);
  }
  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  timeout = remainingTimeout();
  if (timeout == 0) return fail(BackupErrorCode::RestartFailed);
  error = transport.restartDevice(device, timeout);
  if (error != BackupErrorCode::None) {
    return fail(error);
  }
  if (remainingTimeout() == 0) return fail(BackupErrorCode::RestartFailed);
  if (!transitionBackup(job, BackupState::Reconnecting, BackupErrorCode::None,
                        options.clock(options.callbackContext))) {
    return fail(BackupErrorCode::Internal);
  }
  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  timeout = remainingTimeout();
  if (timeout == 0) return fail(BackupErrorCode::ReconnectTimeout);
  error = transport.waitForReconnect(device, timeout,
                                     options.cancelled, options.callbackContext);
  if (error != BackupErrorCode::None) return fail(error);
  if (remainingTimeout() == 0) return fail(BackupErrorCode::ReconnectTimeout);
  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  if (!transitionBackup(job, BackupState::Downloading, BackupErrorCode::None,
                        options.clock(options.callbackContext))) {
    return fail(BackupErrorCode::Internal);
  }

  digest.reset();
  uint64_t offset = 0;
  uint64_t expectedTotal = 0;
  bool haveExpectedTotal = false;
  uint64_t remainingBytes = 0;
  do {
    if (cancelled()) return fail(BackupErrorCode::Cancelled);
    timeout = remainingTimeout();
    if (timeout == 0) return fail(BackupErrorCode::DownloadFailed);

    BackupDownloadChunk chunk;
    error = transport.downloadChunk(device, offset, options.chunkBytes, chunk,
                                   timeout);
    if (error != BackupErrorCode::None) return fail(error);
    if (chunk.bytes.empty())
      return fail(offset == 0 && chunk.remainingBytes == 0
        ? BackupErrorCode::EmptyArchive : BackupErrorCode::IncompleteTransfer);
    if (chunk.bytes.size() > options.chunkBytes)
      return fail(BackupErrorCode::IncompleteTransfer);
    if (offset > options.maxArchiveBytes ||
        chunk.bytes.size() > options.maxArchiveBytes - offset) {
      return fail(BackupErrorCode::TransferLimitExceeded);
    }
    if (chunk.remainingBytes > options.maxArchiveBytes - offset -
                               chunk.bytes.size()) {
      return fail(BackupErrorCode::TransferLimitExceeded);
    }
    const uint64_t total = offset + chunk.bytes.size() + chunk.remainingBytes;
    if (!haveExpectedTotal) {
      expectedTotal = total;
      haveExpectedTotal = true;
    } else if (total != expectedTotal ||
               chunk.remainingBytes >= remainingBytes) {
      return fail(BackupErrorCode::IncompleteTransfer);
    }
    if (offset + chunk.bytes.size() >= expectedTotal &&
        chunk.remainingBytes != 0) {
      return fail(BackupErrorCode::IncompleteTransfer);
    }
    if (!sink.write(chunk.bytes.data(), chunk.bytes.size()))
      return fail(BackupErrorCode::ExportInterrupted);
    if (!digest.update(chunk.bytes.data(), chunk.bytes.size()))
      return fail(BackupErrorCode::IntegrityCheckFailed);
    offset += chunk.bytes.size();
    remainingBytes = chunk.remainingBytes;
    if (remainingTimeout() == 0) return fail(BackupErrorCode::DownloadFailed);
  } while (remainingBytes != 0);

  if (cancelled()) return fail(BackupErrorCode::Cancelled);
  if (offset == 0) return fail(BackupErrorCode::EmptyArchive);
  if (!transitionBackup(job, BackupState::Validating, BackupErrorCode::None,
                        options.clock(options.callbackContext))) {
    return fail(BackupErrorCode::Internal);
  }
  std::string checksum;
  if (!digest.finish(checksum) || !isHexDigest(checksum))
    return fail(BackupErrorCode::IntegrityCheckFailed);
  job.sizeBytes = offset;
  job.checksumSha256 = checksum;
  if (!transitionBackup(job, BackupState::ReadyForExport, BackupErrorCode::None,
                        options.clock(options.callbackContext))) {
    return fail(BackupErrorCode::Internal);
  }
  return BackupErrorCode::None;
}

}  // namespace sfm
