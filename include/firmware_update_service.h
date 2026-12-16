#pragma once

#include <Arduino.h>

#include "firmware_check_schedule.h"
#include "firmware_update_metadata.h"
#include "firmware_update_model.h"

// ESP32-only: RAM cache, scheduling and background task for the self-update
// check. fetchCurrentMetadata() is the only network call and always runs in
// the task, never in loop() or in an HTTP handler.

namespace sfm {

static constexpr uint32_t SELF_UPDATE_CHECK_INTERVAL_MS =
  6UL * 60UL * 60UL * 1000UL;
static constexpr uint32_t SELF_UPDATE_CHECK_INITIAL_DELAY_MS =
  5UL * 60UL * 1000UL;
static constexpr uint32_t SELF_UPDATE_MANUAL_RATE_LIMIT_MS = 60UL * 1000UL;

enum class UpdateCheckState { Disabled, Checking, None, Available, Failed };

inline const char* toString(UpdateCheckState state) {
  switch (state) {
    case UpdateCheckState::Checking: return "checking";
    case UpdateCheckState::None: return "none";
    case UpdateCheckState::Available: return "available";
    case UpdateCheckState::Failed: return "failed";
    case UpdateCheckState::Disabled:
    default: return "disabled";
  }
}

// Immutable copy for readers (handleStatus()). The task is the only writer.
struct SelfUpdateSnapshot {
  UpdateCheckState state = UpdateCheckState::Disabled;
  MetadataError error = MetadataError::None;
  String detail;
  uint32_t checkedAtMs = 0;
  // Filled only when state == Available. Never set while the license is
  // invalid, so no external URL leaks into /api/status.
  firmware_update::UpdateInfo info;
  bool available = false;
};

enum class SelfUpdateTriggerResult { Started, RateLimited };

// Called once from setup(). Creates the mutex and, if the metadata URL was
// compiled in, the background task. Without a URL the state stays Disabled.
void beginSelfUpdateService();

// Called from every loop() iteration. Only cheap scheduling decisions happen
// here; a due check is handed to the task via a task notification.
// "licensed" is the current result of licenseOk().
void processSelfUpdateCheck(bool licensed);

// POST /api/firmware/check. Enforces the 60 s manual rate limit and returns
// whether the check was accepted.
SelfUpdateTriggerResult requestSelfUpdateCheck();

SelfUpdateSnapshot readSelfUpdateSnapshot();

}  // namespace sfm
