#include "firmware_update_installer.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <mbedtls/sha256.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include "firmware_update_metadata.h"
#include "firmware_update_model.h"
#include "license_check.h"

namespace sfm {
namespace {

constexpr uint32_t TASK_STACK_BYTES = 24576;
constexpr UBaseType_t TASK_PRIORITY = 1;
constexpr size_t DOWNLOAD_BLOCK_BYTES = 4096;
constexpr uint32_t HTTP_TIMEOUT_MS = 30000;
// Slightly above the HTTP timeout so a single read cannot trigger the watchdog.
constexpr uint32_t STALL_TIMEOUT_MS = 35000;
constexpr uint32_t HARD_TIMEOUT_MS = 180000;
constexpr uint32_t SHA256_HEX_LENGTH = 64;

SemaphoreHandle_t g_mutex = nullptr;
TaskHandle_t g_task = nullptr;
InstallSnapshot g_snapshot;
std::atomic<bool> g_active{false};
std::atomic<bool> g_taskRunning{false};
std::atomic<bool> g_abortRequested{false};
// Incremented whenever a task is replaced by the watchdog. A stale task must
// no longer write to the snapshot after that.
std::atomic<uint32_t> g_generation{0};
uint32_t g_startedMs = 0;
uint32_t g_lastProgressMs = 0;
bool (*g_busyChecker)() = nullptr;

class SnapshotLock {
 public:
  SnapshotLock() { xSemaphoreTake(g_mutex, portMAX_DELAY); }
  ~SnapshotLock() { xSemaphoreGive(g_mutex); }
};

bool isCurrent(uint32_t generation) {
  return g_generation.load() == generation && !g_abortRequested.load();
}

void setSnapshot(InstallState state, InstallError error, const String& detail,
                 int progress) {
  SnapshotLock lock;
  g_snapshot.state = state;
  g_snapshot.error = error;
  g_snapshot.detail = detail;
  g_snapshot.progress = progress;
}

void fail(uint32_t generation, InstallError error, const String& detail) {
  if (!isCurrent(generation)) return;
  Serial.printf("[SELF-UPDATE] Install aborted: %s\n",
                detail.length() ? detail.c_str() : "unknown error");
  setSnapshot(InstallState::Failed, error, detail, 0);
}

void setProgress(uint32_t generation, int progress) {
  if (!isCurrent(generation)) return;
  SnapshotLock lock;
  if (!isCurrent(generation)) return;
  g_snapshot.state = InstallState::Flashing;
  g_snapshot.progress = std::max(0, std::min(100, progress));
}

bool timedOut(uint32_t now, InstallState state) {
  if (static_cast<int32_t>(now - g_startedMs) >=
      static_cast<int32_t>(HARD_TIMEOUT_MS)) {
    return true;
  }
  if (state != InstallState::Downloading && state != InstallState::Flashing) {
    return false;
  }
  return static_cast<int32_t>(now - g_lastProgressMs) >
         static_cast<int32_t>(STALL_TIMEOUT_MS);
}

// Guarantees mbedtls_sha256_free() on every exit path, including early aborts.
class Sha256Guard {
 public:
  Sha256Guard() {
    mbedtls_sha256_init(&context_);
    ready_ = mbedtls_sha256_starts(&context_, 0) == 0;
  }
  ~Sha256Guard() { mbedtls_sha256_free(&context_); }

  bool valid() const { return ready_; }

  bool update(const uint8_t* bytes, size_t length) {
    return ready_ && mbedtls_sha256_update(&context_, bytes, length) == 0;
  }

  bool finish(uint8_t digest[32]) {
    if (!ready_) return false;
    ready_ = false;
    return mbedtls_sha256_finish(&context_, digest) == 0;
  }

 private:
  mbedtls_sha256_context context_{};
  bool ready_ = false;
};

// Aborts the pending OTA slot unless Update.end() completed successfully.
class UpdateSession {
 public:
  ~UpdateSession() {
    if (begun_ && !ended_) Update.abort();
  }

  bool begin(size_t size) {
    begun_ = Update.begin(size, U_FLASH);
    if (!begun_) Update.printError(Serial);
    return begun_;
  }

  bool write(uint8_t* bytes, size_t length) {
    const size_t written = Update.write(bytes, length);
    if (written != length) Update.printError(Serial);
    return written == length;
  }

  bool end() {
    ended_ = Update.end(true);
    if (!ended_) Update.printError(Serial);
    return ended_;
  }

 private:
  bool begun_ = false;
  bool ended_ = false;
};

// Ensures http.end() and client.stop() in every path after a successful begin.
class HttpSession {
 public:
  HttpSession(HTTPClient& http, WiFiClientSecure& client)
    : http_(http), client_(client) {}
  ~HttpSession() {
    http_.end();
    client_.stop();
  }

 private:
  HTTPClient& http_;
  WiFiClientSecure& client_;
};

InstallError mapMetadataError(MetadataError error) {
  switch (error) {
    case MetadataError::WifiOffline: return InstallError::WifiOffline;
    case MetadataError::HttpStatus: return InstallError::HttpStatus;
    case MetadataError::TooLarge: return InstallError::TooLarge;
    case MetadataError::None:
    case MetadataError::InvalidFormat:
    case MetadataError::BadSignature:
    case MetadataError::VersionInvalid:
    case MetadataError::UrlInvalid:
    case MetadataError::HashInvalid:
    case MetadataError::NotNewer:
    default: return InstallError::MetadataMissing;
  }
}

bool isSha256Hex(const std::string& value) {
  if (value.length() != SHA256_HEX_LENGTH) return false;
  for (char c : value) {
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) continue;
    return false;
  }
  return true;
}

bool digestMatches(const uint8_t digest[32], const std::string& expected) {
  if (!isSha256Hex(expected)) return false;
  static const char digits[] = "0123456789abcdef";
  uint8_t difference = 0;
  for (size_t i = 0; i < 32; ++i) {
    const uint8_t high = static_cast<uint8_t>(
      std::find(digits, digits + 16, expected[i * 2]) - digits);
    const uint8_t low = static_cast<uint8_t>(
      std::find(digits, digits + 16, expected[i * 2 + 1]) - digits);
    difference |= static_cast<uint8_t>(digest[i] ^ ((high << 4) | low));
  }
  return difference == 0;
}

void installerTask(void* parameter) {
  const uint32_t generation =
    static_cast<uint32_t>(reinterpret_cast<uintptr_t>(parameter));

  struct TaskCleanup {
    uint32_t generation;
    ~TaskCleanup() {
      {
        SnapshotLock lock;
        if (isCurrent(generation)) {
          g_task = nullptr;
          g_active.store(false);
        }
        // The watchdog may have invalidated this generation and released the
        // active flag already; the task itself must still be considered running
        // until it really returns so no second task can overlap it.
        g_taskRunning.store(false);
      }
      // An ESP-IDF task must never return from its entry function: doing so
      // aborts the whole system with "FreeRTOS Task ... should not return".
      // This task is one-shot, so delete it explicitly after the snapshot has
      // been cleaned up and the mutex has been released.
      vTaskDelete(nullptr);
    }
  } cleanup{generation};

  if (!isCurrent(generation)) return;
  if (!licenseOk()) {
    fail(generation, InstallError::LicenseInvalid,
         installErrorDetail(InstallError::LicenseInvalid));
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    fail(generation, InstallError::WifiOffline,
         installErrorDetail(InstallError::WifiOffline));
    return;
  }

  setSnapshot(InstallState::Verifying, InstallError::None, String(), 0);

  // Fresh metadata: never trust the cached result from the dashboard.
  const MetadataResult metadata = fetchCurrentMetadata();
  if (!isCurrent(generation)) return;
  if (!metadata.ok) {
    const InstallError error = mapMetadataError(metadata.error);
    fail(generation, error,
         metadata.detail.length() ? metadata.detail
                                  : installErrorDetail(error));
    return;
  }

  firmware_update::SemVersion current;
  // Same policy as the dashboard check (step 7.5): only newer stable releases
  // are installable. A signed pre-release or an older version must not create
  // an install path even when the cached check never offered one.
  if (!firmware_update::parseVersion(SFM_FIRMWARE_VERSION, current) ||
      !firmware_update::isUpdateAvailable(current, metadata.info.version)) {
    fail(generation, InstallError::NotNewer,
         installErrorDetail(InstallError::NotNewer));
    return;
  }
  if (!firmware_update::isAllowedFirmwareUrl(metadata.info.url,
                                              metadata.info.versionText)) {
    fail(generation, InstallError::MetadataMissing,
         F("Update-URL ist nicht zulässig"));
    return;
  }
  if (metadata.info.size == 0) {
    fail(generation, InstallError::SizeMismatch,
         installErrorDetail(InstallError::SizeMismatch));
    return;
  }
  if (metadata.info.size > firmware_update::MAX_FIRMWARE_SIZE_BYTES) {
    fail(generation, InstallError::TooLarge,
         installErrorDetail(InstallError::TooLarge));
    return;
  }
  if (!isSha256Hex(metadata.info.sha256)) {
    fail(generation, InstallError::MetadataMissing,
         F("SHA-256 der Update-Informationen ungültig"));
    return;
  }

  setSnapshot(InstallState::Downloading, InstallError::None, String(), 0);

  // Prepare the OTA slot BEFORE the HTTP request. Update.begin() erases the
  // whole app slot; while that runs the server may already be streaming the
  // body and the TLS connection can time out before the first read.
  std::unique_ptr<uint8_t[]> buffer(
    new (std::nothrow) uint8_t[DOWNLOAD_BLOCK_BYTES]);
  if (!buffer) {
    fail(generation, InstallError::Internal,
         installErrorDetail(InstallError::Internal));
    return;
  }

  UpdateSession update;
  if (!update.begin(static_cast<size_t>(metadata.info.size))) {
    fail(generation, InstallError::UpdateBeginFailed,
         installErrorDetail(InstallError::UpdateBeginFailed));
    return;
  }

  Sha256Guard sha;
  if (!sha.valid()) {
    fail(generation, InstallError::Internal,
         F("SHA-256 konnte nicht initialisiert werden"));
    return;
  }
  Serial.println(F("[SELF-UPDATE] OTA slot prepared; requesting firmware"));

  WiFiClientSecure client;
  client.setInsecure();  // authenticity comes from signature + SHA-256
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  HttpSession httpSession(http, client);

  const String url = metadata.info.url.c_str();
  if (!http.begin(client, url)) {
    fail(generation, InstallError::HttpStatus,
         installErrorDetail(InstallError::HttpStatus));
    return;
  }

  // 302 responses are not followed (redirects disabled above) and therefore
  // cannot redirect the download to a different host (step 7.4).
  const int code = http.GET();
  if (!isCurrent(generation)) return;
  if (code != HTTP_CODE_OK) {
    fail(generation, InstallError::HttpStatus,
         installErrorDetail(InstallError::HttpStatus, code));
    return;
  }

  // getSize() <= 0 also covers a missing Content-Length (or chunked encoding).
  // UPDATE_SIZE_UNKNOWN is deliberately never used on the URL path (step 7.4).
  const int size = http.getSize();
  if (size <= 0 || static_cast<uint32_t>(size) != metadata.info.size) {
    fail(generation, InstallError::SizeMismatch,
         installErrorDetail(InstallError::SizeMismatch));
    return;
  }
  Serial.printf("[SELF-UPDATE] Firmware response OK: size=%d\n", size);

  Stream& stream = http.getStream();
  const size_t totalSize = static_cast<size_t>(size);
  size_t remaining = totalSize;
  setSnapshot(InstallState::Flashing, InstallError::None, String(), 0);

  while (remaining > 0) {
    if (!isCurrent(generation)) return;
    const uint32_t now = millis();
    if (timedOut(now, InstallState::Flashing)) {
      fail(generation, InstallError::Timeout,
           installErrorDetail(InstallError::Timeout));
      return;
    }

    const size_t chunk = std::min(DOWNLOAD_BLOCK_BYTES, remaining);
    const size_t read = stream.readBytes(
      reinterpret_cast<char*>(buffer.get()), chunk);
    if (!isCurrent(generation)) return;
    if (read == 0) {
      Serial.printf(
        "[SELF-UPDATE] Download stalled: remaining=%u available=%d "
        "connected=%d wifi=%d\n",
        static_cast<unsigned>(remaining), stream.available(),
        http.connected() ? 1 : 0, static_cast<int>(WiFi.status()));
      if (http.connected() && !timedOut(millis(), InstallState::Flashing)) {
        vTaskDelay(1);
        continue;
      }
      fail(generation, InstallError::UpdateWriteFailed,
           F("Firmware-Download abgebrochen oder zeitüberschritten"));
      return;
    }
    if (!sha.update(buffer.get(), read)) {
      fail(generation, InstallError::Internal,
           F("SHA-256 konnte nicht berechnet werden"));
      return;
    }
    if (!update.write(buffer.get(), read)) {
      fail(generation, InstallError::UpdateWriteFailed,
           installErrorDetail(InstallError::UpdateWriteFailed));
      return;
    }

    remaining -= read;
    g_lastProgressMs = millis();
    const int progress = static_cast<int>(
      ((totalSize - remaining) * 100U) / totalSize);
    setProgress(generation, progress);
    vTaskDelay(1);  // feed the watchdog and keep the webserver responsive
  }

  // Defensive check for a body longer than the signed size (step 7.4): never
  // flash a truncated image when the transport advertised too few bytes.
  if (stream.available() > 0) {
    fail(generation, InstallError::SizeMismatch,
         installErrorDetail(InstallError::SizeMismatch));
    return;
  }

  setSnapshot(InstallState::Verifying, InstallError::None, String(), 100);

  uint8_t digest[32];
  if (!sha.finish(digest)) {
    fail(generation, InstallError::Internal,
         F("SHA-256 konnte nicht abgeschlossen werden"));
    return;
  }
  if (!digestMatches(digest, metadata.info.sha256)) {
    fail(generation, InstallError::HashMismatch,
         installErrorDetail(InstallError::HashMismatch));
    return;
  }
  if (!update.end()) {
    fail(generation, InstallError::UpdateEndFailed,
         installErrorDetail(InstallError::UpdateEndFailed));
    return;
  }

  setSnapshot(InstallState::RestartPending, InstallError::None, String(), 100);
  Serial.println(F("[SELF-UPDATE] Firmware verified; restarting"));
  vTaskDelay(500 / portTICK_PERIOD_MS);
  ESP.restart();
}

}  // namespace

String installErrorDetail(InstallError error, int httpStatus) {
  switch (error) {
    case InstallError::Busy:
      return F("Another operation is running");
    case InstallError::LicenseInvalid:
      return F("License invalid – update not allowed");
    case InstallError::MetadataMissing:
      return F("No valid update information available");
    case InstallError::WifiOffline:
      return F("No Wi-Fi connection");
    case InstallError::HttpStatus:
      if (httpStatus > 0) {
        return String(F("Firmware not reachable (HTTP ")) + httpStatus + ")";
      }
      return F("Firmware not reachable");
    case InstallError::TooLarge:
      return F("Firmware too large for update slot");
    case InstallError::SizeMismatch:
      return F("Firmware size does not match metadata");
    case InstallError::HashMismatch:
      return F("SHA-256 verification failed – firmware not installed");
    case InstallError::UpdateBeginFailed:
      return F("OTA could not be started");
    case InstallError::UpdateWriteFailed:
      return F("Firmware could not be written");
    case InstallError::UpdateEndFailed:
      return F("Firmware validation failed");
    case InstallError::NotNewer:
      return F("No newer firmware available");
    case InstallError::Timeout:
      return F("Firmware update timed out");
    case InstallError::Internal:
      return F("Internal error during firmware update");
    case InstallError::None:
    default:
      return String();
  }
}

void setFirmwareUpdateBusyChecker(bool (*busyChecker)()) {
  g_busyChecker = busyChecker;
}

void beginFirmwareUpdateInstaller() {
  if (g_mutex) return;
  g_mutex = xSemaphoreCreateMutex();
  if (!g_mutex) {
    Serial.println(F("[SELF-UPDATE] Installer mutex unavailable"));
  }
}

bool startFirmwareUpdate() {
  if (!g_mutex || g_active.load() || g_taskRunning.load()) return false;
  if (g_busyChecker && g_busyChecker()) return false;

  TaskHandle_t task = nullptr;
  {
    SnapshotLock lock;
    if (g_active.load() || g_taskRunning.load()) return false;
    if (g_busyChecker && g_busyChecker()) return false;

    const uint32_t generation = ++g_generation;
    g_abortRequested.store(false);
    g_startedMs = millis();
    g_lastProgressMs = g_startedMs;
    g_snapshot.state = InstallState::Downloading;
    g_snapshot.error = InstallError::None;
    g_snapshot.detail.clear();
    g_snapshot.progress = 0;
    g_active.store(true);
    g_taskRunning.store(true);

    const BaseType_t started = xTaskCreate(
      installerTask, "fwupdate", TASK_STACK_BYTES,
      reinterpret_cast<void*>(static_cast<uintptr_t>(generation)),
      TASK_PRIORITY, &task);
    if (started != pdPASS) {
      g_active.store(false);
      g_taskRunning.store(false);
      g_snapshot.state = InstallState::Failed;
      g_snapshot.error = InstallError::Internal;
      g_snapshot.detail = installErrorDetail(InstallError::Internal);
      return false;
    }
    g_task = task;
  }
  Serial.println(F("[SELF-UPDATE] Installer task started"));
  return true;
}

void processFirmwareUpdateInstaller() {
  if (!g_mutex || !g_active.load()) return;

  InstallState state;
  uint32_t started;
  uint32_t lastProgress;
  {
    SnapshotLock lock;
    state = g_snapshot.state;
    started = g_startedMs;
    lastProgress = g_lastProgressMs;
  }
  const uint32_t now = millis();
  const bool stalled = static_cast<int32_t>(now - lastProgress) >
                       static_cast<int32_t>(STALL_TIMEOUT_MS);
  if (static_cast<int32_t>(now - started) <
        static_cast<int32_t>(HARD_TIMEOUT_MS) &&
      !(stalled && (state == InstallState::Downloading ||
                    state == InstallState::Flashing))) {
    return;
  }

  // Invalidate the task first. If it is still alive it will see the changed
  // generation/abort flag and stop writing to the snapshot.
  g_abortRequested.store(true);
  ++g_generation;
  Update.abort();

  // Do not delete the task: it may currently hold the snapshot mutex. It sees
  // the invalidated generation at its next check and cleans itself up.
  g_task = nullptr;
  {
    SnapshotLock lock;
    g_snapshot.state = InstallState::Failed;
    g_snapshot.error = InstallError::Timeout;
    g_snapshot.detail = installErrorDetail(InstallError::Timeout);
    g_snapshot.progress = 0;
    g_active.store(false);
  }
  Serial.println(F("[SELF-UPDATE] Installer task timed out"));
}

InstallSnapshot getInstallSnapshot() {
  if (!g_mutex) return InstallSnapshot();
  SnapshotLock lock;
  return g_snapshot;
}

bool hasActiveFirmwareUpdate() {
  return g_active.load();
}

bool isFirmwareUpdateTaskRunning() {
  return g_taskRunning.load();
}

}  // namespace sfm
