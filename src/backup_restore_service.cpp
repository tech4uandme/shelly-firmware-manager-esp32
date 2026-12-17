#include "backup_restore_service.h"

#include <algorithm>
#include <cstring>

namespace sfm {

BackupRestoreService::BackupRestoreService(BackupRestoreTransport& transport)
  : transport_(transport) {}

BackupErrorCode BackupRestoreService::begin(const Device& device,
                                            const std::string& key,
                                            uint32_t timeoutMs) {
  reset();
  if (key.size() > BACKUP_RESTORE_KEY_MAX_LENGTH)
    return BackupErrorCode::IntegrityCheckFailed;
  for (unsigned char value : key) {
    if (value < 0x20 || value > 0x7e)
      return BackupErrorCode::IntegrityCheckFailed;
  }
  device_ = device;
  BackupErrorCode error = transport_.inspectRestoreTarget(
    device_, appName_, timeoutMs);
  if (error != BackupErrorCode::None) return error;
  key_ = key;
  active_ = true;
  return BackupErrorCode::None;
}

BackupErrorCode BackupRestoreService::append(const uint8_t* bytes,
                                             size_t length,
                                             uint32_t timeoutMs) {
  if (!active_ || (!bytes && length > 0))
    return BackupErrorCode::Internal;
  if (length > MAX_BACKUP_RESTORE_ARCHIVE_BYTES - receivedBytes_)
    return BackupErrorCode::TransferLimitExceeded;
  for (size_t index = 0;
       index < length && zipPrefixLength_ < sizeof(zipPrefix_); ++index) {
    zipPrefix_[zipPrefixLength_++] = bytes[index];
  }
  if (zipPrefixLength_ == sizeof(zipPrefix_) && !hasValidZipPrefix())
    return BackupErrorCode::IntegrityCheckFailed;
  receivedBytes_ += length;
  return appendChunk(bytes, length, timeoutMs);
}

BackupErrorCode BackupRestoreService::finish(uint32_t timeoutMs) {
  if (!active_ || receivedBytes_ == 0 || !hasValidZipPrefix() ||
      pendingLength_ == 0) {
    return BackupErrorCode::IntegrityCheckFailed;
  }
  const BackupErrorCode uploadError = sendPendingChunk(true, timeoutMs);
  if (uploadError != BackupErrorCode::None) return uploadError;
  if (manifest_.model != device_.model || manifest_.appName != appName_ ||
      manifest_.firmwareVersion != device_.firmware) {
    return BackupErrorCode::CompatibilityUnknown;
  }
  if (manifest_.encrypted && key_.empty())
    return BackupErrorCode::AuthenticationRequired;
  restoreAttempted_ = true;
  const BackupErrorCode restoreError = transport_.restoreBackup(
    device_, manifest_.encrypted ? key_ : std::string(), timeoutMs);
  if (restoreError != BackupErrorCode::None) return restoreError;
  return BackupErrorCode::None;
}

void BackupRestoreService::reset() {
  std::fill(key_.begin(), key_.end(), '\0');
  key_.clear();
  device_ = Device();
  appName_.clear();
  manifest_ = BackupRestoreManifest();
  pendingLength_ = 0;
  zipPrefixLength_ = 0;
  receivedBytes_ = 0;
  sentBytes_ = 0;
  active_ = false;
  restoreAttempted_ = false;
  std::fill(pendingChunk_, pendingChunk_ + sizeof(pendingChunk_), 0);
  std::fill(zipPrefix_, zipPrefix_ + sizeof(zipPrefix_), 0);
}

BackupErrorCode BackupRestoreService::appendChunk(const uint8_t* bytes,
                                                  size_t length,
                                                  uint32_t timeoutMs) {
  size_t offset = 0;
  while (offset < length) {
    if (pendingLength_ == sizeof(pendingChunk_)) {
      const BackupErrorCode error = sendPendingChunk(false, timeoutMs);
      if (error != BackupErrorCode::None) return error;
    }
    const size_t available = sizeof(pendingChunk_) - pendingLength_;
    const size_t copied = std::min(length - offset, available);
    memcpy(pendingChunk_ + pendingLength_, bytes + offset, copied);
    pendingLength_ += copied;
    offset += copied;
  }
  return BackupErrorCode::None;
}

BackupErrorCode BackupRestoreService::sendPendingChunk(
    bool finalChunk, uint32_t timeoutMs) {
  if (pendingLength_ == 0) return BackupErrorCode::IntegrityCheckFailed;
  BackupRestoreManifest manifest;
  const BackupErrorCode error = transport_.uploadRestoreChunk(
    device_, sentBytes_, pendingChunk_, pendingLength_, finalChunk,
    finalChunk ? &manifest : nullptr, timeoutMs);
  if (error != BackupErrorCode::None) return error;
  sentBytes_ += pendingLength_;
  pendingLength_ = 0;
  if (finalChunk) manifest_ = manifest;
  return BackupErrorCode::None;
}

bool BackupRestoreService::hasValidZipPrefix() const {
  return zipPrefixLength_ == sizeof(zipPrefix_) &&
    zipPrefix_[0] == 'P' && zipPrefix_[1] == 'K' &&
    zipPrefix_[2] == 0x03 && zipPrefix_[3] == 0x04;
}

}  // namespace sfm
