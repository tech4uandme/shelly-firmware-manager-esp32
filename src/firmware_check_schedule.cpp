#include "firmware_check_schedule.h"

namespace sfm {

FirmwareCheckSchedule::FirmwareCheckSchedule(uint32_t intervalMs,
                                             uint32_t initialDelayMs)
    : intervalMs_(intervalMs),
      initialDelayMs_(initialDelayMs) {}

void FirmwareCheckSchedule::start(uint32_t nowMs) {
  started_ = true;
  running_ = false;
  nextDueMs_ = nowMs + initialDelayMs_;
}

bool FirmwareCheckSchedule::isDue(uint32_t nowMs) const {
  return started_ && !running_ &&
    static_cast<int32_t>(nowMs - nextDueMs_) >= 0;
}

bool FirmwareCheckSchedule::begin(uint32_t nowMs) {
  if (!isDue(nowMs)) return false;
  running_ = true;
  return true;
}

void FirmwareCheckSchedule::finish(uint32_t nowMs) {
  if (!started_) return;
  running_ = false;
  nextDueMs_ = nowMs + intervalMs_;
}

}  // namespace sfm
