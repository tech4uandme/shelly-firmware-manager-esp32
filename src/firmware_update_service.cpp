#include "firmware_update_service.h"

#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdio>

namespace sfm {
namespace {

constexpr uint32_t TASK_STACK_BYTES = 12288;
constexpr UBaseType_t TASK_PRIORITY = 1;

SemaphoreHandle_t g_mutex = nullptr;
TaskHandle_t g_task = nullptr;
FirmwareCheckSchedule g_schedule{SELF_UPDATE_CHECK_INTERVAL_MS,
                                  SELF_UPDATE_CHECK_INITIAL_DELAY_MS};
SelfUpdateSnapshot g_snapshot;
std::atomic<bool> g_licensed{false};
std::atomic<bool> g_checkQueued{false};
bool g_manualCheckSeen = false;
uint32_t g_lastManualCheckMs = 0;

// Guards snapshot, schedule and manual-check timing. Never held across a
// network call or while waiting for the task.
class SnapshotLock {
 public:
  SnapshotLock() { xSemaphoreTake(g_mutex, portMAX_DELAY); }
  ~SnapshotLock() { xSemaphoreGive(g_mutex); }
};

bool metadataConfigured() {
#if defined(SELF_UPDATE_METADATA_URL)
  return true;
#else
  return false;
#endif
}

void setDisabledLocked(MetadataError error) {
  g_snapshot.state = UpdateCheckState::Disabled;
  g_snapshot.error = error;
  g_snapshot.detail = metadataErrorDetail(error);
  g_snapshot.info = firmware_update::UpdateInfo();
  g_snapshot.available = false;
}

void selfUpdateTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

    bool licensed;
    {
      SnapshotLock lock;
      g_checkQueued.store(false);
      licensed = g_licensed.load();
      if (licensed) {
        g_snapshot.state = UpdateCheckState::Checking;
        g_snapshot.error = MetadataError::None;
        g_snapshot.detail.clear();
        g_snapshot.available = false;
        g_snapshot.info = firmware_update::UpdateInfo();
      } else {
        // The license may have been revoked while the notification was
        // pending. Never publish metadata (and never an external URL) then.
        setDisabledLocked(MetadataError::None);
        g_schedule.finish(millis());
      }
    }
    if (!licensed) continue;

    const MetadataResult result = fetchCurrentMetadata();
    const uint32_t checkedAt = millis();

    UpdateCheckState finalState = UpdateCheckState::Failed;
    String finalDetail;
    String finalVersion;
    {
      SnapshotLock lock;
      g_schedule.finish(checkedAt);
      g_snapshot.checkedAtMs = checkedAt;

      if (!g_licensed.load()) {
        setDisabledLocked(MetadataError::None);
      } else if (!result.ok) {
        g_snapshot.state = UpdateCheckState::Failed;
        g_snapshot.error = result.error;
        g_snapshot.detail = result.detail;
        g_snapshot.info = firmware_update::UpdateInfo();
        g_snapshot.available = false;
      } else {
        firmware_update::SemVersion current;
        if (!firmware_update::parseVersion(SFM_FIRMWARE_VERSION, current)) {
          g_snapshot.state = UpdateCheckState::Failed;
          g_snapshot.error = MetadataError::VersionInvalid;
          g_snapshot.detail = F("Installierte Firmware-Version ungültig");
          g_snapshot.info = firmware_update::UpdateInfo();
          g_snapshot.available = false;
        } else if (!firmware_update::isUpdateAvailable(current,
                                                       result.info.version)) {
          // Covers equal versions and downgrades; isUpdateAvailable() also
          // excludes pre-releases in both directions (Step 1 contract).
          g_snapshot.state = UpdateCheckState::None;
          g_snapshot.error = MetadataError::None;
          g_snapshot.detail.clear();
          g_snapshot.info = firmware_update::UpdateInfo();
          g_snapshot.available = false;
        } else {
          g_snapshot.state = UpdateCheckState::Available;
          g_snapshot.error = MetadataError::None;
          g_snapshot.detail.clear();
          g_snapshot.info = result.info;
          g_snapshot.available = true;
        }
      }
      finalState = g_snapshot.state;
      finalDetail = g_snapshot.detail;
      if (g_snapshot.available) finalVersion = g_snapshot.info.versionText.c_str();
    }

    Serial.printf("[SELF-UPDATE] Check: state=%s version=%s detail=%s\n",
                  toString(finalState),
                  finalVersion.length() ? finalVersion.c_str() : "-",
                  finalDetail.c_str());
  }
}

}  // namespace

void beginSelfUpdateService() {
  g_mutex = xSemaphoreCreateMutex();
  if (!g_mutex) {
    Serial.println(F("[SELF-UPDATE] Snapshot mutex unavailable; check disabled"));
    return;
  }
  g_schedule.start(millis());
  g_licensed.store(false);

#if defined(SELF_UPDATE_METADATA_URL)
  const BaseType_t started = xTaskCreate(selfUpdateTask, "selfupdate",
                                          TASK_STACK_BYTES, nullptr,
                                          TASK_PRIORITY, &g_task);
  if (started != pdPASS) {
    g_task = nullptr;
    Serial.println(F("[SELF-UPDATE] Background task unavailable; check disabled"));
  }
#else
  Serial.println(F("[SELF-UPDATE] Metadata URL not configured; check disabled"));
#endif
}

void processSelfUpdateCheck(bool licensed) {
  if (!g_mutex) return;

  const bool configured = metadataConfigured();
  g_licensed.store(licensed && configured);

  bool notify = false;
  {
    SnapshotLock lock;
    if (!licensed || !configured) {
      setDisabledLocked(MetadataError::None);
      g_checkQueued.store(false);
      return;
    }
    if (WiFi.status() != WL_CONNECTED) {
      setDisabledLocked(MetadataError::WifiOffline);
      return;
    }
    const uint32_t now = millis();
    if (g_checkQueued.load()) return;
    if (g_schedule.isDue(now) && g_schedule.begin(now)) {
      g_checkQueued.store(true);
      notify = true;
    }
  }
  if (notify && g_task) xTaskNotifyGive(g_task);
}

SelfUpdateTriggerResult requestSelfUpdateCheck() {
  if (!g_mutex || !g_task) return SelfUpdateTriggerResult::RateLimited;

  bool notify = false;
  {
    SnapshotLock lock;
    const uint32_t now = millis();
    if (g_manualCheckSeen &&
        static_cast<int32_t>(now - g_lastManualCheckMs) <
          static_cast<int32_t>(SELF_UPDATE_MANUAL_RATE_LIMIT_MS)) {
      return SelfUpdateTriggerResult::RateLimited;
    }
    g_manualCheckSeen = true;
    g_lastManualCheckMs = now;

    // A manual check must also work during the initial delay, so begin() is
    // best effort here; the task always calls finish() and thereby resets the
    // automatic interval. Do not queue a second run while one is pending.
    if (!g_checkQueued.load() &&
        g_snapshot.state != UpdateCheckState::Checking) {
      g_schedule.begin(now);
      g_checkQueued.store(true);
      notify = true;
    }
  }
  if (notify) xTaskNotifyGive(g_task);
  return SelfUpdateTriggerResult::Started;
}

SelfUpdateSnapshot readSelfUpdateSnapshot() {
  if (!g_mutex) return SelfUpdateSnapshot();
  SnapshotLock lock;
  return g_snapshot;
}

}  // namespace sfm
