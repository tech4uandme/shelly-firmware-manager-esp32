#pragma once

#include <cstdint>

namespace sfm {

static constexpr uint32_t FIRMWARE_AUTO_CHECK_INTERVAL_MS =
  24UL * 60UL * 60UL * 1000UL;
static constexpr uint32_t FIRMWARE_AUTO_CHECK_INITIAL_DELAY_MS =
  60UL * 1000UL;

// Schedules one automatic firmware-check run per interval, independently of
// manually triggered checks. The clock is the ESP32 uptime in milliseconds,
// so the interval restarts after a reboot.
class FirmwareCheckSchedule {
 public:
  explicit FirmwareCheckSchedule(
    uint32_t intervalMs = FIRMWARE_AUTO_CHECK_INTERVAL_MS,
    uint32_t initialDelayMs = FIRMWARE_AUTO_CHECK_INITIAL_DELAY_MS);

  void start(uint32_t nowMs);
  bool isDue(uint32_t nowMs) const;
  bool begin(uint32_t nowMs);
  void finish(uint32_t nowMs);
  bool running() const { return running_; }
  uint32_t nextDueMs() const { return nextDueMs_; }

 private:
  uint32_t intervalMs_;
  uint32_t initialDelayMs_;
  uint32_t nextDueMs_ = 0;
  bool started_ = false;
  bool running_ = false;
};

}  // namespace sfm
