#pragma once

#include <Arduino.h>

#include "firmware_update_metadata.h"
#include "firmware_update_model.h"

// ESP32-only: RAM cache and background task for user-triggered self-update
// checks. fetchCurrentMetadata() runs in the task, never in loop() or in an
// HTTP handler.

namespace sfm {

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
  // Filled only when state == Available.
  firmware_update::UpdateInfo info;
  bool available = false;
};

enum class SelfUpdateTriggerResult { Started, RateLimited };

// Called once from setup(). Creates the mutex and, if the metadata URL was
// compiled in, the task used for explicit self-update checks.
void beginSelfUpdateService();

// POST /api/firmware/check. Enforces the 60 s rate limit and returns whether
// the explicitly requested check was accepted.
SelfUpdateTriggerResult requestSelfUpdateCheck();

SelfUpdateSnapshot readSelfUpdateSnapshot();

}  // namespace sfm
