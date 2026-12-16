#pragma once

#include <cstdint>

namespace sfm {

inline uint32_t exponentialBackoffMs(uint8_t attempt, uint32_t initialDelayMs,
                                     uint32_t maxDelayMs) {
  if (!initialDelayMs || !maxDelayMs) return 0;
  uint32_t delay = initialDelayMs < maxDelayMs ? initialDelayMs : maxDelayMs;
  for (uint8_t current = 1; current < attempt && delay < maxDelayMs; ++current) {
    if (delay > maxDelayMs / 2) return maxDelayMs;
    delay *= 2;
  }
  return delay;
}

}  // namespace sfm
