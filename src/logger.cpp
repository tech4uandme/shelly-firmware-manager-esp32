#include "logger.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

namespace sfm {

void Logger::info(const char* message) {
  Serial.printf("[INFO] %s\n", message ? message : "");
}

void Logger::warning(const char* message) {
  Serial.printf("[WARN] %s\n", message ? message : "");
}

void Logger::error(const char* message) {
  Serial.printf("[ERROR] %s\n", message ? message : "");
}

void Logger::diagnostics() {
  Serial.printf("[DIAG] heap_free=%u heap_largest=%u stack_high_water=%u\n",
    static_cast<unsigned>(ESP.getFreeHeap()),
    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)),
    static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}

}  // namespace sfm
