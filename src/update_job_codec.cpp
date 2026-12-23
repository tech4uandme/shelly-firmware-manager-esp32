#include "update_job_codec.h"

namespace sfm {
namespace {

static constexpr uint8_t UPDATE_SCHEMA_VERSION = 2;
static constexpr uint8_t MIN_SUPPORTED_SCHEMA_VERSION = 1;

bool readString(JsonVariantConst value, std::string& output, bool required = false) {
  if (value.isUnbound()) return !required;
  if (!value.is<const char*>()) return false;
  const char* text = value.as<const char*>();
  output = text ? text : "";
  return !required || !output.empty();
}

}  // namespace

bool decodeUpdateJobs(const char* json, size_t length, std::vector<UpdateJob>& jobs,
                      uint32_t& nextId, UpdateStoreError& error) {
  error = UpdateStoreError::None;
  if (!json || !length) {
    error = UpdateStoreError::InvalidJson;
    return false;
  }
  JsonDocument document;
  if (deserializeJson(document, json, length, DeserializationOption::NestingLimit(8))) {
    error = UpdateStoreError::InvalidJson;
    return false;
  }
  if (!document.is<JsonObject>() || !document["jobs"].is<JsonArray>() ||
      !document["schemaVersion"].is<uint8_t>() ||
      !document["nextId"].is<uint32_t>()) {
    error = UpdateStoreError::InvalidDocument;
    return false;
  }
  const uint8_t schemaVersion = document["schemaVersion"].as<uint8_t>();
  if (schemaVersion < MIN_SUPPORTED_SCHEMA_VERSION ||
      schemaVersion > UPDATE_SCHEMA_VERSION) {
    error = UpdateStoreError::UnsupportedVersion;
    return false;
  }
  const JsonArrayConst array = document["jobs"].as<JsonArrayConst>();
  if (array.size() > MAX_UPDATE_HISTORY) {
    error = UpdateStoreError::TooManyJobs;
    return false;
  }

  std::vector<UpdateJob> decoded;
  decoded.reserve(array.size());
  size_t activeCount = 0;
  for (JsonVariantConst item : array) {
    if (!item.is<JsonObjectConst>() || !item["id"].is<uint32_t>() ||
        !item["generation"].is<const char*>() || !item["state"].is<const char*>() ||
        !item["createdMs"].is<uint32_t>() || !item["updatedMs"].is<uint32_t>() ||
        (!item["backupId"].isUnbound() &&
         (!item["backupId"].is<uint32_t>() || !item["backupId"].as<uint32_t>())) ||
        (!item["startedMs"].isUnbound() && !item["startedMs"].is<uint32_t>())) {
      error = UpdateStoreError::InvalidDocument;
      return false;
    }
    UpdateJob job;
    job.id = item["id"].as<uint32_t>();
    job.generation = Generation::Auto;
    if (!job.id || !readString(item["deviceId"], job.deviceId, true) ||
        !readString(item["deviceIp"], job.deviceIp, true) ||
        !readString(item["deviceLabel"], job.deviceLabel) ||
        !readString(item["sourceVersion"], job.sourceVersion) ||
        !readString(item["targetVersion"], job.targetVersion, true) ||
        !readString(item["channel"], job.channel, true) ||
        !readString(item["message"], job.message) ||
        !parseGeneration(item["generation"].as<const char*>(), job.generation) ||
        !parseUpdateJobState(item["state"].as<const char*>(), job.state) ||
        (job.channel != "stable" && job.channel != "beta")) {
      error = UpdateStoreError::InvalidDocument;
      return false;
    }
    job.createdMs = item["createdMs"].as<uint32_t>();
    job.updatedMs = item["updatedMs"].as<uint32_t>();
    job.startedMs = item["startedMs"] | 0U;
    job.backupId = item["backupId"] | 0U;
    if (isActiveUpdateJob(job.state) && ++activeCount > 1) {
      error = UpdateStoreError::InvalidDocument;
      return false;
    }
    decoded.push_back(job);
  }
  jobs.swap(decoded);
  nextId = document["nextId"].as<uint32_t>();
  if (!nextId) nextId = 1;
  return true;
}

bool encodeUpdateJobs(const std::vector<UpdateJob>& jobs, uint32_t nextId,
                      JsonDocument& document) {
  if (jobs.size() > MAX_UPDATE_HISTORY || !nextId) return false;
  document.clear();
  document["schemaVersion"] = UPDATE_SCHEMA_VERSION;
  document["nextId"] = nextId;
  JsonArray array = document["jobs"].to<JsonArray>();
  size_t activeCount = 0;
  for (const UpdateJob& job : jobs) {
    if (!job.id || job.deviceId.empty() || job.deviceIp.empty() ||
        job.targetVersion.empty() ||
        (job.channel != "stable" && job.channel != "beta") ||
        (isActiveUpdateJob(job.state) && ++activeCount > 1)) return false;
    JsonObject item = array.add<JsonObject>();
    item["id"] = job.id;
    item["deviceId"] = job.deviceId;
    item["deviceIp"] = job.deviceIp;
    item["deviceLabel"] = job.deviceLabel;
    if (!job.sourceVersion.empty()) item["sourceVersion"] = job.sourceVersion;
    item["targetVersion"] = job.targetVersion;
    item["channel"] = job.channel;
    item["generation"] = generationName(job.generation);
    item["state"] = updateJobStateName(job.state);
    item["message"] = job.message;
    item["createdMs"] = job.createdMs;
    item["updatedMs"] = job.updatedMs;
    item["startedMs"] = job.startedMs;
    if (job.backupId) item["backupId"] = job.backupId;
  }
  return true;
}

}  // namespace sfm
