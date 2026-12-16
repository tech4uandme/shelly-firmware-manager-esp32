#include "update_job_store.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#include "logger.h"
#include "update_job_codec.h"

namespace sfm {
namespace {

static constexpr char STORE_PATH[] = "/update-jobs.json";
static constexpr char BACKUP_PATH[] = "/update-jobs.json.bak";
static constexpr char TEMP_PATH[] = "/update-jobs.json.tmp";
static constexpr size_t MAX_STORE_SIZE = 32768;

}  // namespace

bool UpdateJobStore::resetRejectedHistory(std::vector<UpdateJob>& jobs,
                                          uint32_t& nextId,
                                          const char* reason) {
  Logger::warning(reason);
  const char* paths[] = {STORE_PATH, BACKUP_PATH, TEMP_PATH};
  for (const char* path : paths) {
    if (LittleFS.exists(path) && !LittleFS.remove(path)) {
      Logger::error("Unable to remove rejected update history data");
      return false;
    }
  }

  jobs.clear();
  nextId = 1;
  if (!save(jobs, nextId)) {
    Logger::error("Unable to initialize empty update history");
    return false;
  }
  Logger::warning("Rejected update history was replaced with an empty history");
  return true;
}

bool UpdateJobStore::load(std::vector<UpdateJob>& jobs, uint32_t& nextId) {
  if (!mounted_) {
    mounted_ = LittleFS.begin(false);
    if (!mounted_) {
      Logger::error("LittleFS mount failed; update history unavailable");
      return false;
    }
  }
  if (!LittleFS.exists(STORE_PATH) && LittleFS.exists(BACKUP_PATH) &&
      !LittleFS.rename(BACKUP_PATH, STORE_PATH)) {
    return resetRejectedHistory(
      jobs, nextId, "Unable to recover update history backup; resetting history");
  }
  if (!LittleFS.exists(STORE_PATH)) {
    nextId = 1;
    return true;
  }
  File file = LittleFS.open(STORE_PATH, "r");
  if (!file) {
    return resetRejectedHistory(
      jobs, nextId, "Unable to open update history; resetting history");
  }
  const size_t length = file.size();
  if (!length || length > MAX_STORE_SIZE) {
    file.close();
    return resetRejectedHistory(
      jobs, nextId, "Update history has invalid size; resetting history");
  }
  std::string json(length, '\0');
  const size_t read = file.readBytes(&json[0], length);
  file.close();
  if (read != length) {
    return resetRejectedHistory(
      jobs, nextId, "Unable to read complete update history; resetting history");
  }
  UpdateStoreError error;
  if (!decodeUpdateJobs(json.c_str(), json.size(), jobs, nextId, error)) {
    return resetRejectedHistory(
      jobs, nextId, "Update history rejected; resetting history");
  }
  return true;
}

bool UpdateJobStore::save(const std::vector<UpdateJob>& jobs, uint32_t nextId) {
  if (!mounted_) {
    mounted_ = LittleFS.begin(false);
    if (!mounted_) {
      Logger::error("LittleFS mount failed; update history unavailable");
      return false;
    }
  }
  JsonDocument document;
  if (!encodeUpdateJobs(jobs, nextId, document)) {
    Logger::error("Update history failed validation");
    return false;
  }
  const size_t expected = measureJson(document);
  if (expected > MAX_STORE_SIZE) {
    Logger::error("Update history exceeds the maximum store size");
    return false;
  }
  File file = LittleFS.open(TEMP_PATH, "w");
  if (!file) {
    Logger::error("Unable to open temporary update history");
    return false;
  }
  const size_t written = serializeJson(document, file);
  file.flush();
  file.close();
  if (written != expected) {
    LittleFS.remove(TEMP_PATH);
    Logger::error("Incomplete update history write");
    return false;
  }
  const bool hadOriginal = LittleFS.exists(STORE_PATH);
  if (hadOriginal) {
    if (LittleFS.exists(BACKUP_PATH)) LittleFS.remove(BACKUP_PATH);
    if (!LittleFS.rename(STORE_PATH, BACKUP_PATH)) {
      LittleFS.remove(TEMP_PATH);
      Logger::error("Unable to back up update history");
      return false;
    }
  }
  if (!LittleFS.rename(TEMP_PATH, STORE_PATH)) {
    if (hadOriginal && !LittleFS.rename(BACKUP_PATH, STORE_PATH))
      Logger::error("Update history replacement and backup recovery failed");
    Logger::error("Unable to finalize update history");
    return false;
  }
  if (hadOriginal) LittleFS.remove(BACKUP_PATH);
  return true;
}

}  // namespace sfm
