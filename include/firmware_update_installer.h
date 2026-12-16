#pragma once

#include <Arduino.h>

// ESP32-only: downloads and verifies the signed firmware URL from current.txt,
// streams it into the unused OTA slot and reboots only after the SHA-256 check.
// No HTTPUpdate/MD5 path is used (see step 5).

namespace sfm {

enum class InstallState {
  Idle, Downloading, Verifying, Flashing, RestartPending, Failed
};

inline const char* toString(InstallState state) {
  switch (state) {
    case InstallState::Downloading: return "downloading";
    case InstallState::Verifying: return "verifying";
    case InstallState::Flashing: return "flashing";
    case InstallState::RestartPending: return "restartPending";
    case InstallState::Failed: return "failed";
    case InstallState::Idle:
    default: return "idle";
  }
}

enum class InstallError {
  None, Busy, LicenseInvalid, MetadataMissing, WifiOffline, HttpStatus,
  TooLarge, SizeMismatch, HashMismatch, UpdateBeginFailed,
  UpdateWriteFailed, UpdateEndFailed,
  // Additional states needed by the installer task itself:
  NotNewer, Timeout, Internal
};

// Short German message for Serial/UI. httpStatus is only used for HttpStatus.
String installErrorDetail(InstallError error, int httpStatus = 0);

struct InstallSnapshot {
  InstallState state = InstallState::Idle;
  InstallError error = InstallError::None;
  String detail;
  int progress = 0;
};

// main.cpp reports device updates, backups and the manual /update upload here.
// The callback must be cheap and must not call back into the installer.
void setFirmwareUpdateBusyChecker(bool (*busyChecker)());

// Creates the snapshot mutex. Call once from setup().
void beginFirmwareUpdateInstaller();

// Never blocks on the network. false means busy or task creation failed; the
// route maps that to 409/500 respectively.
bool startFirmwareUpdate();

// Called from every loop() iteration. A stalled/wedged task is aborted so that
// hasActiveFirmwareUpdate() cannot stay true forever (step 5.8).
void processFirmwareUpdateInstaller();

InstallSnapshot getInstallSnapshot();

// Logical state exposed in /api/status and used by the API. The watchdog
// clears this promptly even if the task is still unwinding.
bool hasActiveFirmwareUpdate();

// Physical exclusion: true until the installer task has actually returned.
// Used to keep other OTA/backup jobs away from the flash during that window.
bool isFirmwareUpdateTaskRunning();

}  // namespace sfm
