#pragma once

#include <cstddef>
#include <vector>

#include <ArduinoJson.h>

#include "update_job.h"

namespace sfm {

enum class UpdateStoreError : uint8_t {
  None,
  InvalidJson,
  UnsupportedVersion,
  InvalidDocument,
  TooManyJobs
};

bool decodeUpdateJobs(const char* json, size_t length, std::vector<UpdateJob>& jobs,
                      uint32_t& nextId, UpdateStoreError& error);
bool encodeUpdateJobs(const std::vector<UpdateJob>& jobs, uint32_t nextId,
                      JsonDocument& document);

}  // namespace sfm
