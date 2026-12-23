#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "device_model.h"

namespace sfm {

static constexpr size_t MAX_UPDATE_HISTORY = MAX_MANAGED_DEVICES;

enum class UpdateJobState : uint8_t {
  Queued,
  Validating,
  Starting,
  Running,
  Verifying,
  Succeeded,
  Failed,
  Cancelled
};

struct UpdateJob {
  uint32_t id = 0;
  std::string deviceId;
  std::string deviceIp;
  std::string deviceLabel;
  std::string sourceVersion;
  std::string targetVersion;
  std::string channel;
  uint32_t backupId = 0;
  Generation generation = Generation::Auto;
  UpdateJobState state = UpdateJobState::Queued;
  std::string message;
  uint32_t createdMs = 0;
  uint32_t updatedMs = 0;
  uint32_t startedMs = 0;
};

const char* updateJobStateName(UpdateJobState state);
bool parseUpdateJobState(const char* value, UpdateJobState& state);
bool isActiveUpdateJob(UpdateJobState state);
bool canTransitionUpdateJob(UpdateJobState from, UpdateJobState to);
bool transitionUpdateJob(UpdateJob& job, UpdateJobState to,
                         const std::string& message, uint32_t nowMs);
void recoverInterruptedUpdateJobs(std::vector<UpdateJob>& jobs, uint32_t nowMs);

}  // namespace sfm
