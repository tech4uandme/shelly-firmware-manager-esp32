#include "update_job.h"

namespace sfm {

const char* updateJobStateName(UpdateJobState state) {
  switch (state) {
    case UpdateJobState::Queued: return "queued";
    case UpdateJobState::Validating: return "validating";
    case UpdateJobState::Starting: return "starting";
    case UpdateJobState::Running: return "running";
    case UpdateJobState::Verifying: return "verifying";
    case UpdateJobState::Succeeded: return "succeeded";
    case UpdateJobState::Failed: return "failed";
    case UpdateJobState::Cancelled: return "cancelled";
    default: return "failed";
  }
}

bool parseUpdateJobState(const char* value, UpdateJobState& state) {
  if (!value) return false;
  if (std::string(value) == "queued") state = UpdateJobState::Queued;
  else if (std::string(value) == "validating") state = UpdateJobState::Validating;
  else if (std::string(value) == "starting") state = UpdateJobState::Starting;
  else if (std::string(value) == "running") state = UpdateJobState::Running;
  else if (std::string(value) == "verifying") state = UpdateJobState::Verifying;
  else if (std::string(value) == "succeeded") state = UpdateJobState::Succeeded;
  else if (std::string(value) == "failed") state = UpdateJobState::Failed;
  else if (std::string(value) == "cancelled") state = UpdateJobState::Cancelled;
  else return false;
  return true;
}

bool isActiveUpdateJob(UpdateJobState state) {
  return state == UpdateJobState::Validating || state == UpdateJobState::Starting ||
    state == UpdateJobState::Running || state == UpdateJobState::Verifying;
}

bool canTransitionUpdateJob(UpdateJobState from, UpdateJobState to) {
  if (to == UpdateJobState::Failed && isActiveUpdateJob(from)) return true;
  switch (from) {
    case UpdateJobState::Queued:
      return to == UpdateJobState::Validating || to == UpdateJobState::Cancelled;
    case UpdateJobState::Validating:
      return to == UpdateJobState::Starting || to == UpdateJobState::Cancelled;
    case UpdateJobState::Starting:
      return to == UpdateJobState::Running;
    case UpdateJobState::Running:
      return to == UpdateJobState::Verifying;
    case UpdateJobState::Verifying:
      return to == UpdateJobState::Succeeded;
    default:
      return false;
  }
}

bool transitionUpdateJob(UpdateJob& job, UpdateJobState to,
                         const std::string& message, uint32_t nowMs) {
  if (!canTransitionUpdateJob(job.state, to)) return false;
  job.state = to;
  job.message = message;
  job.updatedMs = nowMs;
  if (to == UpdateJobState::Running && !job.startedMs) job.startedMs = nowMs;
  return true;
}

void recoverInterruptedUpdateJobs(std::vector<UpdateJob>& jobs, uint32_t nowMs) {
  for (UpdateJob& job : jobs) {
    if (isActiveUpdateJob(job.state)) {
      transitionUpdateJob(job, UpdateJobState::Failed,
                          "ESP32 reboot during the update; result unknown", nowMs);
    }
  }
}

}  // namespace sfm
