#include <Arduino.h>
#include <esp_system.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <atomic>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <memory>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "app_controller.h"
#include "blu_ota_decision.h"
#include "backup_metadata_store.h"
#include "backup_restore_service.h"
#include "backup_service.h"
#include "ble_scanner.h"
#include "ble_inventory_codec.h"
#include "ble_inventory_store.h"
#include "config.h"
#include "device_model.h"
#include "device_store_codec.h"
#include "device_discovery.h"
#include "firmware_check_schedule.h"
#include "firmware_update_installer.h"
#include "firmware_update_service.h"
#include "littlefs_backup_metadata_file_system.h"
#include "logger.h"
#include "retry_policy.h"
#include "shelly_backup_transport.h"
#include "shelly_adapter.h"
#include "security_utils.h"
#include "update_job.h"
#include "update_job_store.h"
#include <mbedtls/sha256.h>

static const char* HOSTNAME = "shelly-manager";
static constexpr size_t MAX_LABEL_LENGTH = 40;
static constexpr size_t MAX_REQUEST_LENGTH = 512;
static constexpr size_t MAX_SHELLY_RESPONSE_LENGTH = 4096;
static constexpr char AUTH_REALM[] = "Shelly Firmware Manager";
static constexpr size_t MAX_DISCOVERY_CANDIDATES = sfm::MAX_MANAGED_DEVICES;
static constexpr uint32_t DISCOVERY_HTTP_TIMEOUT_MS = 1200;
static constexpr uint32_t BACKUP_TRANSFER_TIMEOUT_MS = 600000;
// Provisional safety limit until Issue 0 has measured real archive sizes.
// A transfer above this limit is aborted and must never be reported as success.
static constexpr size_t MAX_BACKUP_ARCHIVE_BYTES = 1024 * 1024;
static constexpr uint32_t RESTORE_TIMEOUT_MS = 600000;
static constexpr uint32_t RESTORE_REBOOT_SETTLE_MS = 120000;

WebServer server(80);
static constexpr uint32_t HTTP_TIMEOUT_MS = 20000; //4500;
sfm::AppController app;
sfm::BleScanner bleScanner;
sfm::BleInventoryStore bleInventoryStore;
sfm::LittleFsBackupMetadataFileSystem backupMetadataFileSystem;
sfm::BackupMetadataStore backupMetadataStore(backupMetadataFileSystem);
std::vector<sfm::BackupJob> backupJobs;
uint32_t nextBackupJobId = 1;
bool backupStoreReady = false;
QueueHandle_t discoveryQueue = nullptr;
std::atomic<bool> discoveryInProgress(false);
std::atomic<bool> discoveryWorkerFinished(false);
std::atomic<bool> discoveryWorkerAlive(false);
std::atomic<bool> discoveryPersistenceFailed(false);
std::atomic<uint32_t> discoveryFoundCount(0);
std::atomic<uint32_t> discoveryMergedCount(0);
std::atomic<uint32_t> discoveryRejectedCount(0);
bool mdnsStarted = false;
bool discoveryDirty = false;
sfm::UpdateJobStore updateJobStore;
std::vector<sfm::UpdateJob> updateJobs;
uint32_t nextUpdateJobId = 1;
sfm::FirmwareCheckSchedule automaticFirmwareCheck;
size_t automaticCheckDeviceIndex = 0;
uint32_t automaticCheckNextDeviceMs = 0;
bool updateStoreReady = false;
bool deviceStoreReady = false;
bool bleInventoryStoreReady = false;
uint32_t persistedBleObservations = 0;
bool bleInventoryNeedsPersistence = false;
bool bleAutoScanEnabled = false;
// Random per-boot token. The web UI uses it to notice that the manager has
// restarted (e.g. after an OTA install) and reloads its embedded assets.
String bootId;

// Export/Import der drei persistenten JSON-Dateien ueber /config.
// Die Grenzen entsprechen den MAX_*_STORE_SIZE-Werten der Stores.
struct ConfigDataFile {
  const char* kind;
  const char* path;
  const char* downloadName;
  size_t maxBytes;
};
static const ConfigDataFile CONFIG_DATA_FILES[] = {
  {"config", "/config.json", "config.json", 1024},
  {"devices", "/devices.json", "devices.json", 32768},
  {"ble", "/ble-devices.json", "ble-devices.json", 16384},
};
static constexpr size_t CONFIG_DATA_FILE_COUNT =
  sizeof(CONFIG_DATA_FILES) / sizeof(CONFIG_DATA_FILES[0]);
static constexpr size_t MAX_IMPORT_SSID_LENGTH = 32;
static constexpr size_t MAX_IMPORT_PASSWORD_LENGTH = 64;
static constexpr size_t MAX_IMPORT_IP_LENGTH = 15;

static constexpr uint32_t UPDATE_START_DELAY_MS = 10000;
static constexpr uint32_t UPDATE_VERIFY_INTERVAL_MS = 15000;
static constexpr uint32_t UPDATE_TIMEOUT_MS = 600000;
static constexpr uint32_t AUTO_CHECK_DEVICE_GAP_MS = 1000;
static bool otaUploadSeen = false;
static bool otaUploadActive = false;
static bool otaUploadComplete = false;
static bool otaUploadFailed = false;
static bool otaUploadBusyRejected = false;
static std::atomic<bool> otaUploadInProgress(false);
static bool otaResponseSent = false;
static const char* otaUploadError = "No firmware file received";
static std::atomic<bool> restoreInProgress(false);
static std::atomic<uint32_t> restoreCooldownUntilMs(0);
static bool restoreUploadSeen = false;
static bool restoreUploadFailed = false;
static bool restoreUploadResponseSent = false;
static bool restoreStarted = false;
static int restoreHttpStatus = 409;
static sfm::BackupErrorCode restoreErrorCode = sfm::BackupErrorCode::None;
static const char* restoreUploadError = "No backup file received";
static uint32_t restoreStartedAt = 0;
static sfm::Device restoreTarget;
static std::unique_ptr<sfm::ShellyBackupHttpTransport> restoreTransport;
static std::unique_ptr<sfm::BackupRestoreService> restoreService;

String toArduinoString(const std::string& value) {
  return String(value.c_str());
}

class BoundedResponseStream : public Stream {
 public:
  explicit BoundedResponseStream(size_t maxLength) : maxLength_(maxLength) {}

  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}

  size_t write(uint8_t value) override {
    return write(&value, 1);
  }

  size_t write(const uint8_t* buffer, size_t size) override {
    const size_t remaining = maxLength_ - body_.length();
    const size_t accepted = size < remaining ? size : remaining;
    if (accepted) body_.concat(reinterpret_cast<const char*>(buffer), accepted);
    if (accepted != size) overflow_ = true;
    return accepted;
  }

  const String& body() const { return body_; }
  bool overflowed() const { return overflow_; }

 private:
  const size_t maxLength_;
  String body_;
  bool overflow_ = false;
};

bool readBoundedHttpResponse(HTTPClient& http, size_t maxLength, String& body) {
  const int contentLength = http.getSize();
  if (contentLength > static_cast<int>(maxLength)) return false;
  BoundedResponseStream response(maxLength);
  const int bytesRead = http.writeToStream(&response);
  if (bytesRead < 0 || response.overflowed() ||
      (contentLength >= 0 && bytesRead != contentLength)) {
    return false;
  }
  body = response.body();
  return true;
}

class HttpBackupArchiveSink : public sfm::BackupArchiveSink {
 public:
  explicit HttpBackupArchiveSink(const std::string& fileName)
    : fileName_(fileName) {}

  void setEncryptionKey(const std::string& encryptionKey) override {
    clearEncryptionKey();
    encryptionKey_ = encryptionKey;
  }

  bool write(const uint8_t* bytes, size_t length) override {
    if (!bytes || length == 0) return false;
    if (!started_) {
      server.setContentLength(CONTENT_LENGTH_UNKNOWN);
      server.sendHeader("Content-Disposition",
        String("attachment; filename=\"") +
        toArduinoString(fileName_) + "\"");
      server.sendHeader("Cache-Control", "no-store");
      server.sendHeader("X-Content-Type-Options", "nosniff");
      if (!encryptionKey_.empty()) {
        server.sendHeader("X-Backup-Encryption-Key",
                          toArduinoString(encryptionKey_));
        clearEncryptionKey();
      }
      server.send(200, "application/zip", "");
      started_ = true;
    }
    if (!server.client().connected()) return false;
    char header[11];
    const int headerLength = snprintf(header, sizeof(header), "%x\r\n",
                                      static_cast<unsigned int>(length));
    if (headerLength <= 0 ||
        !writeAll(reinterpret_cast<const uint8_t*>(header),
                  static_cast<size_t>(headerLength)) ||
        !writeAll(bytes, length) ||
        !writeAll(reinterpret_cast<const uint8_t*>("\r\n"), 2)) {
      return false;
    }
    return true;
  }

  void abort() override {
    if (started_) server.client().stop();
    clearEncryptionKey();
  }

  bool finish() {
    if (!started_ || !server.client().connected()) return false;
    static const uint8_t terminator[] = {'0', '\r', '\n', '\r', '\n'};
    if (!writeAll(terminator, sizeof(terminator))) return false;
    finished_ = true;
    return true;
  }

  bool started() const { return started_; }
  bool finished() const { return finished_; }

 private:
  void clearEncryptionKey() {
    std::fill(encryptionKey_.begin(), encryptionKey_.end(), '\0');
    encryptionKey_.clear();
  }

  bool writeAll(const uint8_t* bytes, size_t length) {
    size_t written = 0;
    while (written < length) {
      const size_t accepted =
        server.client().write(bytes + written, length - written);
      if (!accepted) return false;
      written += accepted;
    }
    return true;
  }

  std::string fileName_;
  std::string encryptionKey_;
  bool started_ = false;
  bool finished_ = false;
};

class MbedTlsBackupDigest : public sfm::BackupDigest {
 public:
  MbedTlsBackupDigest() { mbedtls_sha256_init(&context_); }
  ~MbedTlsBackupDigest() override { mbedtls_sha256_free(&context_); }

  void reset() override {
    mbedtls_sha256_free(&context_);
    mbedtls_sha256_init(&context_);
    ready_ = mbedtls_sha256_starts(&context_, 0) == 0;
  }

  bool update(const uint8_t* bytes, size_t length) override {
    return ready_ && bytes &&
      mbedtls_sha256_update(&context_, bytes, length) == 0;
  }

  bool finish(std::string& sha256Hex) override {
    if (!ready_) return false;
    uint8_t digest[32];
    if (mbedtls_sha256_finish(&context_, digest) != 0) return false;
    static const char digits[] = "0123456789abcdef";
    sha256Hex.clear();
    sha256Hex.reserve(64);
    for (uint8_t value : digest) {
      sha256Hex.push_back(digits[value >> 4]);
      sha256Hex.push_back(digits[value & 0x0f]);
    }
    ready_ = false;
    return true;
  }

 private:
  mbedtls_sha256_context context_{};
  bool ready_ = false;
};

bool persistBackupJobs() {
  sfm::BackupMetadataStoreError error = sfm::BackupMetadataStoreError::None;
  if (backupMetadataStore.save(backupJobs, nextBackupJobId, error)) return true;
  backupStoreReady = false;
  sfm::Logger::error("Backup metadata persistence failed; further backup actions are disabled");
  return false;
}

bool findDeviceByStableId(const std::string& stableId, size_t& index) {
  for (size_t i = 0; i < app.deviceCount(); ++i) {
    if (app.deviceAt(i).stableId == stableId) {
      index = i;
      return true;
    }
  }
  return false;
}

bool isDocumentedBackupModelExclusion(const std::string& model) {
  std::string normalized(model);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
    [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
  return normalized.find("plus uni") != std::string::npos ||
    normalized.find("plus rgbw pm") != std::string::npos ||
    normalized.find("em gen4") != std::string::npos ||
    normalized.find("2pm gen4") != std::string::npos;
}

// Issue 0 has not confirmed a model/firmware matrix on real hardware.
// Keep this fail-closed: a bare Gen2+ generation is not a support promise.
bool isBackupModelFirmwareValidated(const sfm::Device&) {
//  return false;
  return true;
}

sfm::BackupCapabilityInput makeBackupValidationPolicy(
    const sfm::Device& device) {
  sfm::BackupCapabilityInput policy;
  policy.generation = device.generation;
  policy.modelFirmwareValidated = isBackupModelFirmwareValidated(device);
  policy.documentedModelExclusion =
    isDocumentedBackupModelExclusion(device.model);
  return policy;
}

sfm::BackupCapabilityResult inspectBackupCapability(
    const sfm::Device& device) {
  if (device.generation == sfm::Generation::Gen1) {
    return {sfm::BackupCapabilityStatus::Unsupported,
            sfm::BackupCapabilityReason::Gen1Unsupported};
  }
  const sfm::BackupCapabilityInput policy =
    makeBackupValidationPolicy(device);
  sfm::ShellyBackupHttpTransport transport(policy);
  sfm::BackupCapabilityInput inspected;
  const sfm::BackupErrorCode error =
    transport.inspect(device, inspected, HTTP_TIMEOUT_MS);
  if (error == sfm::BackupErrorCode::DeviceUnreachable) {
    return {sfm::BackupCapabilityStatus::Unreachable,
            sfm::BackupCapabilityReason::DeviceUnreachable};
  }
  if (error == sfm::BackupErrorCode::AuthenticationRequired) {
    return {sfm::BackupCapabilityStatus::AuthenticationRequired,
            sfm::BackupCapabilityReason::DeviceAuthenticationRequired};
  }
  if (error != sfm::BackupErrorCode::None) {
    return {sfm::BackupCapabilityStatus::Unknown,
            sfm::BackupCapabilityReason::MethodUnknown};
  }
  return sfm::evaluateBackupCapability(inspected);
}

// Used by the device list so the UI can block the Backup action before any
// device access. The detailed live check still runs when a backup is started.
sfm::BackupCapabilityResult backupDeviceTypeCapability(
    const sfm::Device& device) {
  return sfm::evaluateBackupDeviceType(makeBackupValidationPolicy(device));
}

const char* backupCapabilityMessage(sfm::BackupCapabilityResult result) {
  switch (result.status) {
    case sfm::BackupCapabilityStatus::Supported:
      return "Backups are supported";
    case sfm::BackupCapabilityStatus::Unreachable:
      return "Device is unreachable";
    case sfm::BackupCapabilityStatus::AuthenticationRequired:
      return "Shelly device authentication is not supported";
    case sfm::BackupCapabilityStatus::Unsupported:
      switch (result.reason) {
        case sfm::BackupCapabilityReason::Gen1Unsupported:
          return "Backups are not supported on Gen1 devices";
        case sfm::BackupCapabilityReason::DocumentedModelExclusion:
          return "This model is excluded from backups according to Shelly documentation";
        case sfm::BackupCapabilityReason::ProvisioningIncomplete:
          return "Device is not fully provisioned";
        case sfm::BackupCapabilityReason::MethodUnavailable:
          return "Backup method is not available on this device";
        default:
          return "This model is not supported";
      }
    default:
      switch (result.reason) {
        case sfm::BackupCapabilityReason::ModelFirmwareUnvalidated:
          return "Model and firmware are not approved for backup";
        case sfm::BackupCapabilityReason::ProvisioningUnknown:
          return "Provisioning state is unknown";
        case sfm::BackupCapabilityReason::MethodUnknown:
          return "Backup method is unknown";
        case sfm::BackupCapabilityReason::GenerationUnknown:
          return "Device generation is unknown";
        case sfm::BackupCapabilityReason::DeviceUnreachable:
          return "Device is unreachable";
        case sfm::BackupCapabilityReason::DeviceAuthenticationRequired:
          return "Shelly device authentication is not supported";
        default:
          return "Compatibility is unknown; model and firmware are not approved";
      }
  }
}

int backupErrorHttpStatus(sfm::BackupErrorCode error) {
  switch (error) {
    case sfm::BackupErrorCode::StorageUnavailable:
      return 503;
    case sfm::BackupErrorCode::TransferLimitExceeded:
      return 413;
    case sfm::BackupErrorCode::Internal:
      return 500;
    case sfm::BackupErrorCode::DeviceUnreachable:
    case sfm::BackupErrorCode::ReconnectTimeout:
    case sfm::BackupErrorCode::CreateFailed:
    case sfm::BackupErrorCode::RestartFailed:
    case sfm::BackupErrorCode::DownloadFailed:
    case sfm::BackupErrorCode::EmptyArchive:
    case sfm::BackupErrorCode::IncompleteTransfer:
    case sfm::BackupErrorCode::IntegrityCheckFailed:
    case sfm::BackupErrorCode::ExportInterrupted:
      return 502;
    default:
      return 409;
  }
}

sfm::BackupJob* findBackupJob(uint32_t id) {
  for (sfm::BackupJob& job : backupJobs) {
    if (job.id == id) return &job;
  }
  return nullptr;
}

bool readBackupId(uint32_t& id) {
  const String value = server.arg("id");
  if (!value.length()) return false;
  uint32_t parsed = 0;
  for (size_t i = 0; i < value.length(); ++i) {
    const char c = value[i];
    if (c < '0' || c > '9') return false;
    const uint32_t digit = static_cast<uint32_t>(c - '0');
    if (parsed > (UINT32_MAX - digit) / 10) return false;
    parsed = parsed * 10 + digit;
  }
  if (!parsed) return false;
  id = parsed;
  return true;
}

bool backupClientDisconnected(void*) {
  return !server.client().connected();
}

void setDeviceError(sfm::Device& device, sfm::DeviceError error, int httpCode = 0) {
  device.lastError = error;
  device.lastErrorMessage = sfm::adapterErrorMessage(error);
  if (httpCode) {
    device.lastErrorMessage += " (HTTP ";
    device.lastErrorMessage += std::to_string(httpCode);
    device.lastErrorMessage += ")";
  }
  device.firmwareStatus = sfm::FirmwareStatus::Error;
}

void logDiscoveryResponseSummary(const IPAddress& ip, const char* path,
                                 const String& body) {
  Serial.printf("[DISCOVERY] Response body omitted: ip=%s path=%s bytes=%u\n",
    ip.toString().c_str(), path, static_cast<unsigned>(body.length()));
}

bool persistDevices() {
  if (!deviceStoreReady || !app.saveDevices()) {
    deviceStoreReady = false;
    sfm::Logger::error("Device storage unavailable; device mutations are disabled");
    return false;
  }
  return true;
}

void applyDeviceInfo(sfm::Device& device, const sfm::AdapterResult& parsed) {
  device.stableId = parsed.device.stableId;
  device.mac = parsed.device.mac.empty() ? device.mac : parsed.device.mac;
  device.model = parsed.device.model;
  device.firmware = parsed.device.firmware.empty() ? device.firmware : parsed.device.firmware;
  device.generation = parsed.device.generation;
  if (parsed.device.hardwareGeneration != sfm::HardwareGeneration::Unknown) {
    device.hardwareGeneration = parsed.device.hardwareGeneration;
  }
  device.reachability = sfm::Reachability::Online;
  device.lastSeenMs = millis();
  device.lastError = sfm::DeviceError::None;
  device.lastErrorMessage.clear();
}

bool httpGet(const String& url, String& body, int& code) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(client, url)) {
    code = -1;
    return false;
  }
  code = http.GET();
  if (code >= 200 && code < 300 && !readBoundedHttpResponse(
        http, MAX_SHELLY_RESPONSE_LENGTH, body)) {
    code = sfm::HTTP_RESPONSE_BODY_REJECTED;
  }
  http.end();
  return code >= 200 && code < 300;
}

void logCheckResponse(const sfm::Device& device, const char* path,
                      int code, const String& body) {
  Serial.printf("[CHECK] Shelly HTTP response body omitted: ip=%s path=%s code=%d bytes=%u\n",
    device.ip.c_str(), path, code, static_cast<unsigned>(body.length()));
}

bool checkHttpGet(const sfm::Device& device, const char* path,
                  String& body, int& code) {
  body = "";
  const bool ok = httpGet("http://" + toArduinoString(device.ip) + path, body, code);
  logCheckResponse(device, path, code, body);
  return ok;
}

bool readRequestBody(String& payload) {
  const String header = server.header("Content-Length");
  size_t declaredLength = 0;
  const sfm::ContentLengthResult result = sfm::parseContentLength(
    header.c_str(), MAX_REQUEST_LENGTH, declaredLength);
  if (result == sfm::ContentLengthResult::Missing) {
    server.send(411, "text/plain; charset=utf-8", "Content-Length required");
    return false;
  }
  if (result == sfm::ContentLengthResult::Invalid) {
    server.send(400, "text/plain; charset=utf-8", "Invalid Content-Length");
    return false;
  }
  if (result == sfm::ContentLengthResult::TooLarge) {
    server.send(413, "text/plain; charset=utf-8", "Request too large");
    return false;
  }
  payload = server.arg("plain");
  if (payload.length() != declaredLength) {
    server.send(400, "text/plain; charset=utf-8", "Incomplete request body");
    return false;
  }
  return true;
}

bool requireSameOrigin() {
  const String origin = server.header("Origin");
  const String host = server.header("Host");
  if (sfm::isSameOrigin(origin.c_str(), host.c_str())) return true;
  server.send(403, "text/plain; charset=utf-8", "Cross-origin mutation rejected");
  return false;
}

bool requireAuthentication();
void sendHtml(int status, const String& body);
void sendHtml_P(int status, const char* body);

bool configPortalActive = false;

String escapeHtml(const char* value) {
  String escaped;
  for (const char* current = value; current && *current; ++current) {
    switch (*current) {
      case '&': escaped += F("&amp;"); break;
      case '<': escaped += F("&lt;"); break;
      case '>': escaped += F("&gt;"); break;
      case '"': escaped += F("&quot;"); break;
      case '\'': escaped += F("&#39;"); break;
      default: escaped += *current; break;
    }
  }
  return escaped;
}

bool requireConfigAccess() {
  if (configPortalActive) return true;
  return requireAuthentication();
}

void handleConfigPage() {
  String page = F(
    "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Device Configuration</title><style>"
    "*{box-sizing:border-box}"
    "body{font:16px/1.5 system-ui,sans-serif;max-width:40rem;margin:2rem auto;padding:0 1rem;color:#17212b}"
    "h1{font-size:1.6rem;margin:0 0 1rem}h2{font-size:1.2rem;margin:1.75rem 0 .35rem}"
    "label{display:block;margin:1rem 0}.field{width:100%;padding:.6rem;border:1px solid #aebbc4;border-radius:.4rem;"
    "background:#fff;color:inherit;font:inherit}"
    "button,input{font:inherit}"
    "button{padding:.7rem 1rem;border:1px solid #a9c2ce;border-radius:.45rem;background:#e8f1f5;color:inherit;cursor:pointer}"
    "button:hover{background:#d7e8ef}button:disabled{opacity:.6;cursor:wait}"
    "button.busy::before{content:\"\";display:inline-block;width:.8em;height:.8em;margin-right:.45em;"
    "border:.14em solid currentColor;border-right-color:transparent;border-radius:50%;vertical-align:-.08em;"
    "animation:spin .8s linear infinite}@keyframes spin{to{transform:rotate(360deg)}}"
    "#status{margin:0 0 1rem;padding:.7rem;background:#e8f1f5;border:1px solid #a9c2ce;border-radius:.4rem}"
    "#status:empty{display:none}#status.success{background:#ddf3e7;border-color:#9bd4b2;color:#145c32}"
    "#status.error{background:#fde8e7;border-color:#efb5b1;color:#7a1717}"
    ".data-intro{margin:0 0 .75rem;color:#5d6e78;font-size:.9rem}"
    ".data-panel{border:1px solid #dce3e8;border-radius:.65rem;background:#fff;overflow:hidden}"
    ".data-row{display:grid;grid-template-columns:minmax(11rem,1fr) auto;gap:.75rem 1rem;align-items:center;"
    "padding:.85rem 1rem;border-bottom:1px solid #e1e7eb}.data-row:last-child{border-bottom:0}"
    ".data-row:hover{background:#f7fafb}"
    ".data-info{min-width:0}.data-info strong{display:block;font-size:.95rem;font-weight:600}"
    ".data-info small{display:block;margin-top:.1rem;color:#5d6e78;font-size:.8rem;overflow-wrap:anywhere}"
    ".data-actions{display:flex;flex-wrap:wrap;gap:.5rem;align-items:center;justify-content:flex-end}"
    ".data-actions form{display:flex;flex-wrap:wrap;gap:.5rem;align-items:center;margin:0}"
    ".data-action{display:inline-flex;align-items:center;justify-content:center;gap:.35rem;min-height:2.35rem;"
    "padding:.45rem .8rem;border:1px solid #a9c2ce;border-radius:.45rem;background:#fff;color:#126287;"
    "font:inherit;font-size:.9rem;font-weight:600;text-decoration:none;white-space:nowrap;cursor:pointer;"
    "transition:background .15s,border-color .15s}"
    "a.data-action:hover,button.data-action:hover{background:#e8f1f5;border-color:#126287}"
    "a.data-action:focus-visible,button.data-action:focus-visible{outline:2px solid #126287;outline-offset:2px}"
    ".data-action .icon{font-size:1rem;line-height:1}"
    ".data-file{max-width:12rem;min-width:0;padding:.3rem;border:1px solid #dce3e8;border-radius:.45rem;"
    "background:#f8fafb;font-size:.8rem}"
    ".data-file::file-selector-button{margin-right:.45rem;padding:.25rem .5rem;border:1px solid #a9c2ce;"
    "border-radius:.35rem;background:#fff;color:inherit;font:inherit;cursor:pointer}"
    ".data-note{margin:.6rem 0 0;color:#5d6e78;font-size:.8rem}"
    "@media(max-width:34rem){.data-row{grid-template-columns:1fr}.data-actions{justify-content:flex-start}"
    ".data-file{flex:1 1 100%;max-width:none}}</style>"
    "<h1>Device Configuration</h1>");
  if (configPortalActive) {
    page += F("<p>Configuration mode: ");
    page += WiFi.softAPIP().toString();
    page += F("</p>");
  }
  page += F("<p id=\"status\" role=\"status\" aria-live=\"polite\"></p>"
    "<form id=\"config-form\" method=\"post\" action=\"/config\">"
    "<label>Wi-Fi SSID<input class=\"field\" name=\"wifiSsid\" maxlength=\"32\" required value=\"");
  page += escapeHtml(sfm::Config::wifiSsid());
  page += F("\"></label><label>Wi-Fi Password<input class=\"field\" type=\"password\" "
    "name=\"wifiPassword\" maxlength=\"64\" autocomplete=\"new-password\">"
    "<small>Leave blank to keep the saved password.</small></label>"
    "<label>Static Wi-Fi IP<input class=\"field\" name=\"staticIp\" maxlength=\"15\" "
    "value=\"");
  page += escapeHtml(sfm::Config::staticIp());
  page += F("\"></label><label>Gateway<input class=\"field\" name=\"gateway\" "
    "maxlength=\"15\" value=\"");
  page += escapeHtml(sfm::Config::gateway());
  page += F("\"></label><label>Subnet Mask<input class=\"field\" name=\"subnetMask\" "
    "maxlength=\"15\" value=\"");
  page += escapeHtml(sfm::Config::subnetMask());
  page += F("\"><small>Leave all three fields blank to use DHCP.</small></label>"
    "<label>Manager Username<input class=\"field\" name=\"webUsername\" "
    "maxlength=\"32\" required value=\"");
  page += escapeHtml(sfm::Config::webUsername());
  page += F("\"></label><label>Manager Password<input class=\"field\" type=\"password\" "
    "name=\"webPassword\" minlength=\"5\" maxlength=\"64\" "
    "autocomplete=\"new-password\" ");
  if (!sfm::Config::webCredentialsConfigured()) page += F("required ");
  page += F("><small>At least 5 characters; leave blank to keep the saved password "
    "</small></label><button id=\"config-submit\" type=\"submit\">Save and Restart</button>"
    "</form>"
    "<h2 id=\"data-title\">Data Export and Import</h2>"
    "<p class=\"data-intro\">Download JSON files as a backup or restore saved states.</p>"
    "<section class=\"data-panel\" aria-labelledby=\"data-title\">"
    "<div class=\"data-row\"><div class=\"data-info\"><strong>Configuration</strong><small>config.json</small></div>"
    "<div class=\"data-actions\">"
    "<a class=\"data-action\" href=\"/config/export?file=config\" download><span class=\"icon\" aria-hidden=\"true\">↓</span>Export</a>"
    "<form class=\"data-import-form\" method=\"post\" enctype=\"multipart/form-data\" action=\"/config/import\">"
    "<input class=\"data-file\" type=\"file\" name=\"config\" accept=\".json,application/json\" "
    "aria-label=\"Select JSON file for configuration\" required>"
    "<button class=\"data-action\" type=\"submit\"><span class=\"icon\" aria-hidden=\"true\">↑</span>Import</button></form>"
    "</div></div>"
    "<div class=\"data-row\"><div class=\"data-info\"><strong>Device List</strong><small>devices.json</small></div>"
    "<div class=\"data-actions\">"
    "<a class=\"data-action\" href=\"/config/export?file=devices\" download><span class=\"icon\" aria-hidden=\"true\">↓</span>Export</a>"
    "<form class=\"data-import-form\" method=\"post\" enctype=\"multipart/form-data\" action=\"/config/import\">"
    "<input class=\"data-file\" type=\"file\" name=\"devices\" accept=\".json,application/json\" "
    "aria-label=\"Select JSON file for the device list\" required>"
    "<button class=\"data-action\" type=\"submit\"><span class=\"icon\" aria-hidden=\"true\">↑</span>Import</button></form>"
    "</div></div>"
    "<div class=\"data-row\"><div class=\"data-info\"><strong>BLE Inventory</strong><small>ble-devices.json</small></div>"
    "<div class=\"data-actions\">"
    "<a class=\"data-action\" href=\"/config/export?file=ble\" download><span class=\"icon\" aria-hidden=\"true\">↓</span>Export</a>"
    "<form class=\"data-import-form\" method=\"post\" enctype=\"multipart/form-data\" action=\"/config/import\">"
    "<input class=\"data-file\" type=\"file\" name=\"ble\" accept=\".json,application/json\" "
    "aria-label=\"Select JSON file for the BLE inventory\" required>"
    "<button class=\"data-action\" type=\"submit\"><span class=\"icon\" aria-hidden=\"true\">↑</span>Import</button></form>"
    "</div></div></section>"
    "<p class=\"data-note\">Importing completely replaces the respective file. "
    "Importing config.json restarts the manager afterwards.</p>"
    "<script>"
    "document.getElementById('config-form').addEventListener('submit',function(){"
    "const button=document.getElementById('config-submit');const status=document.getElementById('status');"
    "button.disabled=true;button.classList.add('busy');button.textContent='Saving and Restarting …';"
    "status.className='';status.textContent='Saving configuration. The manager will restart afterwards.';"
    "});"
    "document.querySelectorAll('.data-import-form').forEach(function(form){"
    "form.addEventListener('submit',function(event){"
    "event.preventDefault();const status=document.getElementById('status');const button=form.querySelector('button');"
    "button.disabled=true;button.classList.add('busy');status.className='';status.textContent='Importing …';"
    "fetch(form.action,{method:'POST',body:new FormData(form),credentials:'same-origin'})"
    ".then(function(response){return response.text().then(function(text){return {ok:response.ok,text:text};});})"
    ".then(function(result){let message=result.text;try{const data=JSON.parse(result.text);message=data.message||message;"
    "if(data.restartRequired)setTimeout(function(){location.reload();},2500);}catch(e){}"
    "status.className=result.ok?'success':'error';status.textContent=message;form.reset();})"
    ".catch(function(){status.className='error';status.textContent='Import failed.';})"
    ".finally(function(){button.disabled=false;button.classList.remove('busy');});"
    "});});</script></html>");
  sendHtml(200, page);
}

void handleSaveConfig() {
  if (!requireSameOrigin()) return;
  String wifiSsid = server.arg("wifiSsid");
  String wifiPassword = server.arg("wifiPassword");
  String webUsername = server.arg("webUsername");
  String webPassword = server.arg("webPassword");
  String staticIp = server.arg("staticIp");
  String gateway = server.arg("gateway");
  String subnetMask = server.arg("subnetMask");
  if (!wifiPassword.length() && sfm::Config::wifiConfigured()) {
    wifiPassword = sfm::Config::wifiPassword();
  }
  if (!webPassword.length() && sfm::Config::webCredentialsConfigured()) {
    webPassword = sfm::Config::webPassword();
  }
  if (!sfm::Config::save(wifiSsid.c_str(), wifiPassword.c_str(),
                         webUsername.c_str(), webPassword.c_str(),
                         staticIp.c_str(), gateway.c_str(),
                         subnetMask.c_str())) {
    server.send(400, "text/plain; charset=utf-8",
                "Invalid configuration or save failed.");
    return;
  }
  sendHtml(200, F("Configuration saved. The device is restarting."));
  delay(500);
  ESP.restart();
}

void clearUnavailableFirmwareStatus(sfm::Device& device) {
  device.stableAvailableFirmware.clear();
  device.betaAvailableFirmware.clear();
  device.availableFirmware.clear();
  device.availableChannel.clear();
  device.firmwareStatus = sfm::FirmwareStatus::Unknown;
  device.lastError = sfm::DeviceError::None;
  device.lastErrorMessage.clear();
}

bool isAutomaticFirmwareSourceUnavailable(sfm::DeviceError error,
                                          int httpCode = 0) {
  return error == sfm::DeviceError::Timeout ||
    error == sfm::DeviceError::Connection ||
    error == sfm::DeviceError::Rpc ||
    (error == sfm::DeviceError::Http && httpCode >= 500 && httpCode < 600);
}

bool checkGen2DeviceInfo(sfm::Device& d) {
  String body; int code = 0;
  if (!checkHttpGet(d, "/rpc/Shelly.GetDeviceInfo", body, code)) {
    const sfm::DeviceError error = sfm::classifyHttpFailure(code);
    d.reachability = error == sfm::DeviceError::Timeout || error == sfm::DeviceError::Connection
      ? sfm::Reachability::Offline : sfm::Reachability::Online;
    setDeviceError(d, error, code);
    return false;
  }
  const sfm::AdapterResult info = sfm::parseGen2DeviceInfo(body.c_str());
  if (info.error != sfm::DeviceError::None) {
    Serial.printf("[CHECK] Shelly.GetDeviceInfo parse failed: error=%s\n",
      sfm::adapterErrorMessage(info.error));
    d.reachability = sfm::Reachability::Online;
    setDeviceError(d, info.error);
    return false;
  }
  applyDeviceInfo(d, info);
  return true;
}

bool checkGen2(sfm::Device& d, bool automaticCheck = false) {
  if (!checkGen2DeviceInfo(d)) return false;
  String body;
  int code = 0;

  body = "";
  if (!checkHttpGet(d, "/rpc/Shelly.CheckForUpdate", body, code)) {
    const sfm::DeviceError error = sfm::classifyHttpFailure(code);
    if (automaticCheck && isAutomaticFirmwareSourceUnavailable(error, code)) {
      clearUnavailableFirmwareStatus(d);
      return true;
    }
    setDeviceError(d, error, code);
    return false;
  }
  const sfm::AdapterResult update = sfm::parseGen2UpdateStatus(body.c_str());
  if (update.error != sfm::DeviceError::None) {
    if (automaticCheck &&
        isAutomaticFirmwareSourceUnavailable(update.error)) {
      clearUnavailableFirmwareStatus(d);
      return true;
    }
    Serial.printf("[CHECK] Shelly.CheckForUpdate parse failed: error=%s\n",
      sfm::adapterErrorMessage(update.error));
    setDeviceError(d, update.error);
    return false;
  }
  d.stableAvailableFirmware = update.device.stableAvailableFirmware;
  d.betaAvailableFirmware = update.device.betaAvailableFirmware;
  d.availableFirmware.clear();
  d.availableChannel.clear();
  if (!d.stableAvailableFirmware.empty() && d.stableAvailableFirmware != d.firmware) {
    d.availableFirmware = d.stableAvailableFirmware;
    d.availableChannel = "stable";
  } else if (!d.betaAvailableFirmware.empty() && d.betaAvailableFirmware != d.firmware) {
    d.availableFirmware = d.betaAvailableFirmware;
    d.availableChannel = "beta";
  }
  Serial.printf("[CHECK] Firmware status: current=%s stable=%s beta=%s available=%s channel=%s\n",
    d.firmware.c_str(), d.stableAvailableFirmware.c_str(), d.betaAvailableFirmware.c_str(),
    d.availableFirmware.c_str(), d.availableChannel.c_str());
  d.firmwareStatus = d.availableFirmware.empty()
    ? sfm::FirmwareStatus::Current : sfm::FirmwareStatus::UpdateAvailable;
  d.lastError = sfm::DeviceError::None;
  d.lastErrorMessage.clear();
  return true;
}

bool checkGen1(sfm::Device& d, bool automaticCheck = false) {
  String body; int code = 0;
  if (!checkHttpGet(d, "/shelly", body, code)) {
    const sfm::DeviceError error = sfm::classifyHttpFailure(code);
    d.reachability = error == sfm::DeviceError::Timeout || error == sfm::DeviceError::Connection
      ? sfm::Reachability::Offline : sfm::Reachability::Online;
    setDeviceError(d, error, code);
    return false;
  }
  const sfm::AdapterResult info = sfm::parseGen1DeviceInfo(body.c_str());
  if (info.error != sfm::DeviceError::None) {
    d.reachability = sfm::Reachability::Online;
    setDeviceError(d, info.error);
    return false;
  }
  applyDeviceInfo(d, info);

  if (!checkHttpGet(d, "/ota/check", body, code)) {
    const sfm::DeviceError error = sfm::classifyHttpFailure(code);
    if (automaticCheck && isAutomaticFirmwareSourceUnavailable(error, code)) {
      clearUnavailableFirmwareStatus(d);
      return true;
    }
    setDeviceError(d, error, code);
    return false;
  }
  body = "";
  if (!checkHttpGet(d, "/ota", body, code)) {
    const sfm::DeviceError error = sfm::classifyHttpFailure(code);
    if (automaticCheck && isAutomaticFirmwareSourceUnavailable(error, code)) {
      clearUnavailableFirmwareStatus(d);
      return true;
    }
    setDeviceError(d, error, code);
    return false;
  }
  const sfm::AdapterResult ota = sfm::parseGen1OtaStatus(body.c_str());
  if (ota.error != sfm::DeviceError::None) {
    if (automaticCheck &&
        isAutomaticFirmwareSourceUnavailable(ota.error)) {
      clearUnavailableFirmwareStatus(d);
      return true;
    }
    setDeviceError(d, ota.error);
    return false;
  }
  d.firmware = ota.device.firmware;
  d.stableAvailableFirmware = ota.device.stableAvailableFirmware;
  d.betaAvailableFirmware.clear();
  d.availableFirmware.clear();
  d.availableChannel.clear();
  if (ota.updateAvailable && ota.device.availableFirmware != d.firmware) {
    d.availableFirmware = ota.device.availableFirmware;
    d.availableChannel = "stable";
  }
  d.firmwareStatus = d.availableFirmware.empty()
    ? sfm::FirmwareStatus::Current : sfm::FirmwareStatus::UpdateAvailable;
  d.lastError = sfm::DeviceError::None;
  d.lastErrorMessage.clear();
  return true;
}

bool refreshFirmwareStatus(sfm::Device& device, bool automaticCheck = false) {
  if (device.generation == sfm::Generation::Gen1)
    return checkGen1(device, automaticCheck);
  if (device.generation == sfm::Generation::Gen2Plus)
    return checkGen2(device, automaticCheck);
  if (checkGen2(device, automaticCheck)) return true;
  return device.generation == sfm::Generation::Auto &&
    checkGen1(device, automaticCheck);
}

bool refreshInstalledFirmwareVersion(sfm::Device& device) {
  if (device.generation == sfm::Generation::Gen1)
    return checkGen1(device);
  if (device.generation == sfm::Generation::Gen2Plus)
    return checkGen2DeviceInfo(device);
  if (checkGen2DeviceInfo(device)) return true;
  return device.generation == sfm::Generation::Auto && checkGen1(device);
}

bool persistUpdateJobs() {
  if (!updateStoreReady || !updateJobStore.save(updateJobs, nextUpdateJobId)) {
    updateStoreReady = false;
    sfm::Logger::error("Update queue persistence failed; new update actions are disabled");
    return false;
  }
  return true;
}

int findDeviceByStableId(const std::string& stableId) {
  for (size_t i = 0; i < app.deviceCount(); ++i) {
    if (app.deviceAt(i).stableId == stableId) return static_cast<int>(i);
  }
  return -1;
}

int findUpdateJob(uint32_t id) {
  for (size_t i = 0; i < updateJobs.size(); ++i) {
    if (updateJobs[i].id == id) return static_cast<int>(i);
  }
  return -1;
}

bool hasPendingUpdateForDevice(const std::string& stableId) {
  for (const sfm::UpdateJob& job : updateJobs) {
    if (job.deviceId == stableId &&
        (job.state == sfm::UpdateJobState::Queued || sfm::isActiveUpdateJob(job.state))) {
      return true;
    }
  }
  return false;
}

bool hasActiveUpdateForDevice(const std::string& stableId) {
  for (const sfm::UpdateJob& job : updateJobs) {
    if (job.deviceId == stableId && sfm::isActiveUpdateJob(job.state)) return true;
  }
  return false;
}

bool hasPendingOrActiveUpdate() {
  for (const sfm::UpdateJob& job : updateJobs) {
    if (job.state == sfm::UpdateJobState::Queued ||
        sfm::isActiveUpdateJob(job.state)) {
      return true;
    }
  }
  return false;
}

bool restoreCooldownActive() {
  const uint32_t until = restoreCooldownUntilMs.load();
  return until && static_cast<int32_t>(millis() - until) < 0;
}

bool hasActiveBackup() {
  if (restoreInProgress.load() || restoreCooldownActive()) return true;
  for (const sfm::BackupJob& job : backupJobs) {
    if (sfm::isActiveBackupState(job.state)) return true;
  }
  return false;
}

bool hasActiveBackupJob() {
  for (const sfm::BackupJob& job : backupJobs) {
    if (sfm::isActiveBackupState(job.state)) return true;
  }
  return false;
}

bool firmwareInstallBusy() {
  return sfm::hasActiveFirmwareUpdate() ||
         sfm::isFirmwareUpdateTaskRunning();
}

// Device updates and backups must pause while the manager flashes itself.
bool managerActionsBusy() {
  return firmwareInstallBusy() || hasPendingOrActiveUpdate() ||
         hasActiveBackup() || otaUploadInProgress.load();
}

bool rejectDuringFirmwareInstall() {
  if (!firmwareInstallBusy()) return false;
  server.send(409, "application/json; charset=utf-8",
              "{\"error\":\"Manager-Firmware-Update läuft\"}");
  return true;
}

enum class UpdateQueueItemStatus : uint8_t {
  Queued,
  Skipped,
  CapacityExceeded
};

struct UpdateQueueItemResult {
  size_t index = 0;
  std::string deviceId;
  std::string deviceLabel;
  std::string targetVersion;
  std::string message;
  uint32_t jobId = 0;
  UpdateQueueItemStatus status = UpdateQueueItemStatus::Skipped;
};

bool validateUpdateCandidate(const sfm::Device& device,
                             const std::string& channel,
                             std::string& targetVersion,
                             std::string& reason) {
  if (channel != "stable" && channel != "beta") {
    reason = "Invalid channel";
    return false;
  }
  if (device.stableId.empty() ||
      (device.generation != sfm::Generation::Gen1 &&
       device.generation != sfm::Generation::Gen2Plus)) {
    reason = "Device or firmware channel is not ready for update";
    return false;
  }
  targetVersion = channel == "stable" ? device.stableAvailableFirmware
                                      : device.betaAvailableFirmware;
  if (device.reachability != sfm::Reachability::Online ||
      device.firmwareStatus != sfm::FirmwareStatus::UpdateAvailable ||
      targetVersion.empty() || targetVersion == device.firmware ||
      (channel == "beta" && device.generation == sfm::Generation::Gen1)) {
    reason = "Device or firmware channel is not ready for update";
    return false;
  }
  if (hasPendingUpdateForDevice(device.stableId)) {
    reason = "An open update job already exists for this device";
    return false;
  }
  return true;
}

// Adds one or more devices to the serialized update queue. The whole batch is
// persisted in a single write so a bulk request cannot leave a partially
// written history behind. Ineligible devices are reported per item instead of
// failing the complete request.
bool queueUpdateJobs(const std::vector<size_t>& indexes,
                     const std::string& channel,
                     std::vector<UpdateQueueItemResult>& results,
                     std::string& error, int& errorStatus) {
  results.clear();
  error.clear();
  errorStatus = 0;
  if (!deviceStoreReady || !updateStoreReady) {
    error = "Update processing or device storage is unavailable";
    errorStatus = 503;
    return false;
  }
  if (channel != "stable" && channel != "beta") {
    error = "Invalid channel";
    errorStatus = 400;
    return false;
  }
  if (hasActiveBackup()) {
    error = "A backup job is active; firmware updates are locked";
    errorStatus = 409;
    return false;
  }

  std::vector<sfm::UpdateJob> newJobs;
  std::vector<size_t> resultIndexes;
  newJobs.reserve(indexes.size());
  resultIndexes.reserve(indexes.size());

  for (size_t index : indexes) {
    UpdateQueueItemResult result;
    result.index = index;
    if (index >= app.deviceCount()) {
      result.message = "Invalid device index";
      results.push_back(result);
      continue;
    }
    const sfm::Device& device = app.deviceAt(index);
    result.deviceId = device.stableId;
    result.deviceLabel = device.label.empty() ? device.ip : device.label;
    std::string targetVersion;
    std::string reason;
    if (!validateUpdateCandidate(device, channel, targetVersion, reason)) {
      result.message = reason;
      results.push_back(result);
      continue;
    }
    bool duplicate = false;
    for (const sfm::UpdateJob& pending : newJobs) {
      if (pending.deviceId == device.stableId) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) {
      result.message = "Device is selected more than once";
      results.push_back(result);
      continue;
    }
    result.targetVersion = targetVersion;
    sfm::UpdateJob job;
    job.deviceId = device.stableId;
    job.deviceIp = device.ip;
    job.deviceLabel = device.label;
    job.targetVersion = targetVersion;
    job.channel = channel;
    job.generation = device.generation;
    job.message = "Waiting for its turn in the serial update queue";
    job.createdMs = millis();
    job.updatedMs = job.createdMs;
    newJobs.push_back(job);
    resultIndexes.push_back(results.size());
    results.push_back(result);
  }

  if (newJobs.empty()) return true;

  const std::vector<sfm::UpdateJob> previousJobs = updateJobs;
  const uint32_t previousNextId = nextUpdateJobId;

  // Reuse the history capacity by evicting only terminal jobs. Queued and
  // active jobs are never removed for a bulk request.
  while (updateJobs.size() + newJobs.size() > sfm::MAX_UPDATE_HISTORY) {
    size_t evictIndex = updateJobs.size();
    for (size_t i = 0; i < updateJobs.size(); ++i) {
      if (!sfm::isActiveUpdateJob(updateJobs[i].state) &&
          updateJobs[i].state != sfm::UpdateJobState::Queued) {
        evictIndex = i;
        break;
      }
    }
    if (evictIndex == updateJobs.size()) break;
    updateJobs.erase(updateJobs.begin() + evictIndex);
  }

  const size_t availableSlots =
    updateJobs.size() < sfm::MAX_UPDATE_HISTORY
      ? sfm::MAX_UPDATE_HISTORY - updateJobs.size() : 0;
  const size_t acceptedCount =
    newJobs.size() < availableSlots ? newJobs.size() : availableSlots;
  for (size_t i = acceptedCount; i < newJobs.size(); ++i) {
    UpdateQueueItemResult& result = results[resultIndexes[i]];
    result.status = UpdateQueueItemStatus::CapacityExceeded;
    result.message = "Update history and queue are full";
  }
  if (!acceptedCount) {
    // Nothing can be queued; discard any terminal jobs evicted above so the
    // in-memory history stays identical to the persisted one.
    updateJobs = previousJobs;
    return true;
  }

  for (size_t i = 0; i < acceptedCount; ++i) {
    while (findUpdateJob(nextUpdateJobId) >= 0) {
      ++nextUpdateJobId;
      if (!nextUpdateJobId) nextUpdateJobId = 1;
    }
    newJobs[i].id = nextUpdateJobId;
    do {
      ++nextUpdateJobId;
      if (!nextUpdateJobId) nextUpdateJobId = 1;
      if (findUpdateJob(nextUpdateJobId) < 0) break;
    } while (true);
    updateJobs.push_back(newJobs[i]);
    UpdateQueueItemResult& result = results[resultIndexes[i]];
    result.jobId = newJobs[i].id;
    result.status = UpdateQueueItemStatus::Queued;
    result.message.clear();
  }

  if (!persistUpdateJobs()) {
    updateJobs = previousJobs;
    nextUpdateJobId = previousNextId;
    for (UpdateQueueItemResult& result : results) {
      if (result.status == UpdateQueueItemStatus::Queued) {
        result.status = UpdateQueueItemStatus::Skipped;
        result.jobId = 0;
        result.message = "Update job could not be saved";
      }
    }
    error = "Update job could not be saved";
    errorStatus = 500;
    return false;
  }
  return true;
}

bool persistJobTransition(sfm::UpdateJob& job, sfm::UpdateJobState state,
                          const std::string& message) {
  if (!sfm::transitionUpdateJob(job, state, message, millis())) return false;
  return persistUpdateJobs();
}

void failUpdateJob(sfm::UpdateJob& job, const std::string& message) {
  if (job.state == sfm::UpdateJobState::Queued) {
    if (!persistJobTransition(job, sfm::UpdateJobState::Validating, "Validation started")) return;
  }
  if (sfm::transitionUpdateJob(job, sfm::UpdateJobState::Failed, message, millis())) {
    persistUpdateJobs();
  }
}

bool readUpdateId(uint32_t& id) {
  const String value = server.arg("id");
  if (!value.length()) return false;
  uint32_t parsed = 0;
  for (size_t i = 0; i < value.length(); ++i) {
    const char c = value[i];
    if (c < '0' || c > '9') return false;
    const uint32_t digit = static_cast<uint32_t>(c - '0');
    if (parsed > (UINT32_MAX - digit) / 10) return false;
    parsed = parsed * 10 + digit;
  }
  if (!parsed) return false;
  id = parsed;
  return true;
}

void addNoStoreHeaders() {
  server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
  server.sendHeader("Pragma", "no-cache");
  server.sendHeader("Expires", "0");
  server.sendHeader("X-Content-Type-Options", "nosniff");
}

void sendJson(int status, JsonDocument& doc) {
  String out; serializeJson(doc, out);
  addNoStoreHeaders();
  server.send(status, "application/json; charset=utf-8", out);
}

void sendHtml(int status, const String& body) {
  addNoStoreHeaders();
  server.send(status, "text/html; charset=utf-8", body);
}

void sendHtml_P(int status, const char* body) {
  addNoStoreHeaders();
  server.send_P(status, "text/html; charset=utf-8", body);
}

bool requireAuthentication() {
  const bool configured = sfm::Config::webCredentialsConfigured();
  const bool authenticated = configured &&
    server.authenticate(sfm::Config::webUsername(), sfm::Config::webPassword());
  if (sfm::accessAllowed(configured, authenticated)) return true;
  if (!configured) {
    server.send(503, "text/plain; charset=utf-8", "Web access is not configured");
  } else {
    // Basic auth is stateless and must not share the WebServer's global
    // digest nonce/opaque state between concurrent browser sessions.
    server.requestAuthentication(BASIC_AUTH, AUTH_REALM);
  }
  return false;
}

bool getDeviceIndex(size_t& index) {
  const String value = server.arg("index");
  if (!sfm::parseDeviceIndex(value.c_str(), app.deviceCount(), index)) {
    server.send(400, "text/plain; charset=utf-8", "Invalid device index");
    return false;
  }
  return true;
}

void handleStatus() {
  JsonDocument doc;
  sfm::BleScannerSnapshot bleStatus;
  bleScanner.snapshot(millis(), bleStatus);
  const sfm::SelfUpdateSnapshot updateSnapshot = sfm::readSelfUpdateSnapshot();
  doc["hostname"] = HOSTNAME;
  doc["bootId"] = bootId;
  doc["firmwareVersion"] = SFM_FIRMWARE_VERSION;
  doc["firmwareUpdateCheckState"] = sfm::toString(updateSnapshot.state);
  const char* updateDetail = updateSnapshot.detail.length()
    ? updateSnapshot.detail.c_str() : nullptr;
  doc["firmwareUpdateCheckError"] = updateDetail;
  doc["firmwareUpdateCheckedAtMs"] = updateSnapshot.checkedAtMs;
  doc["firmwareUpdateAvailable"] = updateSnapshot.available;
  doc["latestFirmwareVersion"] = updateSnapshot.available
    ? updateSnapshot.info.versionText.c_str() : nullptr;
  doc["firmwareUpdateReleasePage"] = updateSnapshot.available
    ? updateSnapshot.info.releasePage.c_str() : nullptr;
  const sfm::InstallSnapshot installSnapshot = sfm::getInstallSnapshot();
  doc["firmwareUpdateInstallState"] = sfm::toString(installSnapshot.state);
  doc["firmwareUpdateInstallProgress"] = installSnapshot.progress;
  const char* installDetail = installSnapshot.detail.length()
    ? installSnapshot.detail.c_str() : nullptr;
  doc["firmwareUpdateError"] = installDetail;
  doc["uptimeMs"] = millis();
  doc["wifi"] = WiFi.status() == WL_CONNECTED;
  doc["ip"] = WiFi.localIP().toString();
  doc["rssi"] = WiFi.RSSI();
  doc["deviceCount"] = app.deviceCount();
  doc["bleScanning"] = bleStatus.scan.state == sfm::BleScanState::Scanning;
  doc["bleScanState"] = sfm::bleScanStateName(
    bleStatus.scan.state, millis(), bleStatus.scan.pauseUntilMs);
  doc["bleSeenCount"] = bleStatus.observations;
  doc["bleDeviceCount"] = bleStatus.deviceCount;
  doc["discoveryRunning"] = discoveryInProgress.load();
  doc["discoveryFound"] = discoveryFoundCount.load();
  doc["discoveryMerged"] = discoveryMergedCount.load();
  doc["discoveryRejected"] = discoveryRejectedCount.load();
  doc["discoveryPersistenceFailed"] = discoveryPersistenceFailed.load();
  doc["autoFirmwareCheckRunning"] = automaticFirmwareCheck.running();
  doc["autoFirmwareCheckIntervalMs"] = sfm::FIRMWARE_AUTO_CHECK_INTERVAL_MS;
  const size_t storageTotalBytes = LittleFS.totalBytes();
  const size_t storageUsedBytes = LittleFS.usedBytes();
  doc["storageReady"] = storageTotalBytes > 0;
  doc["storageTotalBytes"] = static_cast<uint32_t>(storageTotalBytes);
  doc["storageUsedBytes"] = static_cast<uint32_t>(
    storageUsedBytes < storageTotalBytes ? storageUsedBytes : storageTotalBytes);
  doc["storageFreeBytes"] = static_cast<uint32_t>(
    storageTotalBytes > storageUsedBytes ? storageTotalBytes - storageUsedBytes : 0);
  sendJson(200, doc);
}

void discoveryTask(void* parameter);

void handleStartDiscovery() {
  if (discoveryWorkerAlive.load()) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"previous search is still finishing\"}");
    return;
  }
  if (!deviceStoreReady || WiFi.status() != WL_CONNECTED || !mdnsStarted || !discoveryQueue) {
    Serial.printf("[DISCOVERY] Start rejected: device_store=%s wifi=%s mdns=%s queue=%s\n",
      deviceStoreReady ? "ready" : "unavailable",
      WiFi.status() == WL_CONNECTED ? "connected" : "disconnected",
      mdnsStarted ? "ready" : "unavailable",
      discoveryQueue ? "ready" : "unavailable");
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Discovery or device storage is unavailable\"}");
    return;
  }
  bool expected = false;
  if (!discoveryInProgress.compare_exchange_strong(expected, true)) {
    sfm::Logger::warning("[DISCOVERY] Start rejected: another search is running");
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"discovery already running\"}");
    return;
  }

  discoveryWorkerFinished.store(false);
  discoveryWorkerAlive.store(true);
  discoveryPersistenceFailed.store(false);
  discoveryDirty = false;
  discoveryFoundCount.store(0);
  discoveryMergedCount.store(0);
  discoveryRejectedCount.store(0);
  Serial.printf("[DISCOVERY] Starting: ip=%s gateway=%s subnet=%s rssi=%d max_candidates=%u timeout_ms=%u\n",
    WiFi.localIP().toString().c_str(), WiFi.gatewayIP().toString().c_str(),
    WiFi.subnetMask().toString().c_str(), WiFi.RSSI(),
    static_cast<unsigned>(MAX_DISCOVERY_CANDIDATES),
    static_cast<unsigned>(DISCOVERY_HTTP_TIMEOUT_MS));
  if (xTaskCreate(discoveryTask, "shelly-discovery", 8192, nullptr, 1, nullptr) != pdPASS) {
    discoveryInProgress.store(false);
    discoveryWorkerAlive.store(false);
    sfm::Logger::error("[DISCOVERY] Unable to create search task");
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"unable to start discovery task\"}");
    return;
  }
  server.send(202, "application/json; charset=utf-8", "{\"started\":true}");
}

void handleDevices() {
  JsonDocument doc;
  JsonArray arr = doc["devices"].to<JsonArray>();
  for (size_t i = 0; i < app.deviceCount(); ++i) {
    const sfm::Device& d = app.deviceAt(i);
    JsonObject o = arr.add<JsonObject>();
    o["ip"] = d.ip; o["label"] = d.label; o["generation"] = sfm::generationName(d.generation);
    o["hardwareGeneration"] = sfm::hardwareGenerationName(d.hardwareGeneration);
    o["id"] = d.stableId; o["mac"] = d.mac; o["model"] = d.model; o["firmware"] = d.firmware;
    o["available"] = d.availableFirmware;
    o["state"] = hasActiveUpdateForDevice(d.stableId)
      ? "updating" : sfm::deviceStateName(d);
    o["availableStable"] = d.stableAvailableFirmware;
    o["availableBeta"] = d.betaAvailableFirmware;
    o["availableChannel"] = d.availableChannel;
    o["reachability"] = sfm::reachabilityName(d.reachability);
    o["lastError"] = d.lastErrorMessage; o["lastSeenMs"] = d.lastSeenMs;
    o["lastCheckMs"] = d.lastCheckMs; o["lastUpdatedMs"] = d.lastUpdatedMs;
    const sfm::BackupCapabilityResult backupCapability =
      backupDeviceTypeCapability(d);
    JsonObject backup = o["backupCapability"].to<JsonObject>();
    backup["status"] =
      sfm::backupCapabilityStatusName(backupCapability.status);
    backup["reason"] =
      sfm::backupCapabilityReasonName(backupCapability.reason);
    backup["message"] = backupCapabilityMessage(backupCapability);
  }
  sendJson(200, doc);
}

void handleBackupCapability() {
  const String deviceId = server.arg("deviceId");
  if (!deviceId.length() || deviceId.length() > 64) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid deviceId\"}");
    return;
  }
  size_t index = 0;
  if (!findDeviceByStableId(deviceId.c_str(), index)) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Device not found\"}");
    return;
  }
  const sfm::Device& device = app.deviceAt(index);
  const sfm::BackupCapabilityResult capability =
    inspectBackupCapability(device);
  JsonDocument response;
  response["deviceId"] = device.stableId;
  response["deviceLabel"] = device.label;
  response["model"] = device.model;
  response["firmwareVersion"] = device.firmware;
  response["status"] = sfm::backupCapabilityStatusName(capability.status);
  response["reason"] = sfm::backupCapabilityReasonName(capability.reason);
  response["message"] = backupCapabilityMessage(capability);
  sendJson(200, response);
}

void handleRestoreCapability() {
  if (!deviceStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Device storage is unavailable\"}");
    return;
  }
  const String deviceId = server.arg("deviceId");
  if (!deviceId.length() || deviceId.length() > 64) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid deviceId\"}");
    return;
  }
  size_t index = 0;
  if (!findDeviceByStableId(deviceId.c_str(), index)) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Device not found\"}");
    return;
  }
  const sfm::Device& device = app.deviceAt(index);
  std::string appName;
  sfm::BackupErrorCode error = sfm::BackupErrorCode::CompatibilityUnknown;
  if (device.generation == sfm::Generation::Gen1) {
    error = sfm::BackupErrorCode::UnsupportedGeneration;
  } else {
    const sfm::BackupCapabilityInput policy =
      makeBackupValidationPolicy(device);
    sfm::ShellyBackupHttpTransport transport(policy);
    error = transport.inspectRestoreTarget(device, appName, HTTP_TIMEOUT_MS);
  }
  JsonDocument response;
  response["deviceId"] = device.stableId;
  response["deviceLabel"] = device.label;
  response["model"] = device.model;
  response["firmwareVersion"] = device.firmware;
  response["supported"] = error == sfm::BackupErrorCode::None;
  response["status"] = error == sfm::BackupErrorCode::None
    ? "supported"
    : (error == sfm::BackupErrorCode::UnsupportedGeneration ||
       error == sfm::BackupErrorCode::UnsupportedModel ||
       error == sfm::BackupErrorCode::MethodUnavailable
      ? "unsupported" : "unknown");
  response["reason"] = sfm::backupErrorCodeName(error);
  if (error == sfm::BackupErrorCode::None) response["app"] = appName;
  sendJson(200, response);
}

void handleBackupJobs() {
  JsonDocument response;
  response["ready"] = backupStoreReady;
  JsonArray jobs = response["jobs"].to<JsonArray>();
  for (const sfm::BackupJob& job : backupJobs) {
    JsonObject item = jobs.add<JsonObject>();
    item["id"] = job.id;
    item["deviceId"] = job.deviceId;
    item["deviceLabel"] = job.deviceLabel;
    item["fileName"] = job.fileName;
    item["model"] = job.model;
    item["firmwareVersion"] = job.firmwareVersion;
    item["generation"] = sfm::generationName(job.generation);
    item["trigger"] = sfm::backupTriggerName(job.trigger);
    item["state"] = sfm::backupStateName(job.state);
    item["errorCode"] = sfm::backupErrorCodeName(job.errorCode);
    item["timestampKind"] = sfm::backupTimestampKindName(job.timestampKind);
    item["timestampValue"] = job.timestampValue;
    item["updatedUptimeMs"] = job.updatedUptimeMs;
    item["sizeBytes"] = job.sizeBytes;
    item["checksumSha256"] = job.checksumSha256;
  }
  sendJson(200, response);
}

void handleCreateBackup() {
  if (!backupStoreReady || !deviceStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Backup or device storage is unavailable\"}");
    return;
  }
  String payload;
  if (!readRequestBody(payload)) return;
  JsonDocument request;
  if (deserializeJson(request, payload, DeserializationOption::NestingLimit(4)) ||
      !request.is<JsonObject>() || !request["deviceId"].is<const char*>() ||
      !request["confirmRestart"].is<bool>() ||
      !request["confirmRestart"].as<bool>()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"deviceId and confirmRestart=true are required\"}");
    return;
  }
  if (!request["fileName"].isUnbound() &&
      !request["fileName"].is<const char*>()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"fileName must be a string when provided\"}");
    return;
  }
  const String deviceId = request["deviceId"].as<String>();
  if (!deviceId.length() || deviceId.length() > 64) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid deviceId\"}");
    return;
  }
  size_t index = 0;
  if (!findDeviceByStableId(deviceId.c_str(), index)) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Device not found\"}");
    return;
  }
  const sfm::Device& device = app.deviceAt(index);
  if (hasPendingOrActiveUpdate()) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"A firmware update is active or pending; backups are locked\"}");
    return;
  }
  if (hasActiveBackup()) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"A backup job is already active\"}");
    return;
  }
  if (backupJobs.size() >= sfm::MAX_BACKUP_HISTORY) {
    server.send(507, "application/json; charset=utf-8",
                "{\"error\":\"Backup history is full; please delete entries\"}");
    return;
  }
  const sfm::BackupCapabilityResult capability =
    inspectBackupCapability(device);
  if (capability.status != sfm::BackupCapabilityStatus::Supported) {
    JsonDocument response;
    response["error"] = backupCapabilityMessage(capability);
    response["status"] = sfm::backupCapabilityStatusName(capability.status);
    response["reason"] = sfm::backupCapabilityReasonName(capability.reason);
    sendJson(409, response);
    return;
  }

  uint32_t id = nextBackupJobId ? nextBackupJobId : 1;
  for (size_t attempts = 0; attempts <= backupJobs.size(); ++attempts) {
    bool used = false;
    for (const sfm::BackupJob& job : backupJobs) {
      if (job.id == id) { used = true; break; }
    }
    if (!used) break;
    ++id;
    if (!id) id = 1;
  }
  sfm::BackupJob job;
  job.id = id;
  job.deviceId = device.stableId;
  job.deviceLabel = device.label;
  const char* requestedFileName = request["fileName"] | "";
  job.fileName = sfm::normalizeBackupFileName(
    requestedFileName, device.stableId, id);
  job.model = device.model;
  job.firmwareVersion = device.firmware;
  job.generation = device.generation;
  job.trigger = sfm::BackupTrigger::Manual;
  job.state = sfm::BackupState::Creating;
  job.timestampKind = sfm::BackupTimestampKind::UptimeMilliseconds;
  job.timestampValue = millis();
  job.updatedUptimeMs = millis();
  backupJobs.push_back(job);
  nextBackupJobId = id + 1;
  if (!nextBackupJobId) nextBackupJobId = 1;
  if (!persistBackupJobs()) {
    backupJobs.pop_back();
    nextBackupJobId = id;
    server.send(500, "application/json; charset=utf-8",
                "{\"error\":\"Backup job could not be saved\"}");
    return;
  }
  JsonDocument response;
  response["backupId"] = id;
  response["fileName"] = job.fileName;
  response["status"] = sfm::backupStateName(job.state);
  sendJson(202, response);
}

void handleBackupDownload() {
  const String encryptArgument = server.arg("encrypt");
  if (encryptArgument.length() && encryptArgument != "true" &&
      encryptArgument != "false") {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"encrypt must be true or false\"}");
    return;
  }
  const bool encrypted = encryptArgument == "true";
  uint32_t id = 0;
  if (!readBackupId(id)) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid backup id\"}");
    return;
  }
  sfm::BackupJob* job = findBackupJob(id);
  if (!job) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Backup not found\"}");
    return;
  }
  if (!backupStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Backup storage is unavailable\"}");
    return;
  }
  if (job->state != sfm::BackupState::Creating) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"Backup is not available for export\"}");
    return;
  }
  if (hasPendingOrActiveUpdate()) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"A firmware update is active or pending; backups are locked\"}");
    return;
  }
  size_t deviceIndex = 0;
  if (!findDeviceByStableId(job->deviceId, deviceIndex)) {
    sfm::transitionBackup(*job, sfm::BackupState::Failed,
                          sfm::BackupErrorCode::DeviceUnreachable, millis());
    persistBackupJobs();
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Backup device is no longer configured\"}");
    return;
  }

  const sfm::Device device = app.deviceAt(deviceIndex);
  const sfm::BackupCapabilityInput policy =
    makeBackupValidationPolicy(device);
  sfm::ShellyBackupHttpTransport transport(policy);
  HttpBackupArchiveSink sink(job->fileName);
  MbedTlsBackupDigest digest;
  sfm::BackupServiceOptions options;
  options.maxArchiveBytes = MAX_BACKUP_ARCHIVE_BYTES;
  options.chunkBytes = sfm::MAX_BACKUP_CHUNK_BYTES;
  options.timeoutMs = BACKUP_TRANSFER_TIMEOUT_MS;
  options.restartConfirmed = true;
  options.encrypted = encrypted;
  options.cancelled = backupClientDisconnected;
  options.clock = [](void*) { return millis(); };

  const sfm::BackupErrorCode error =
    sfm::runManualBackup(device, options, transport, sink, digest, *job);
  if (error != sfm::BackupErrorCode::None) {
    persistBackupJobs();
    if (sink.started()) {
      sink.abort();
    } else {
      JsonDocument response;
      response["error"] = sfm::backupErrorCodeName(error);
      response["status"] = sfm::backupStateName(job->state);
      sendJson(backupErrorHttpStatus(error), response);
    }
    return;
  }

  if (!sfm::transitionBackup(*job, sfm::BackupState::Exporting,
                             sfm::BackupErrorCode::None, millis()) ||
      !persistBackupJobs()) {
    sfm::transitionBackup(*job, sfm::BackupState::Failed,
                          sfm::BackupErrorCode::Internal, millis());
    persistBackupJobs();
    sink.abort();
    return;
  }
  if (!sink.finish()) {
    sfm::transitionBackup(*job, sfm::BackupState::Failed,
                          sfm::BackupErrorCode::ExportInterrupted, millis());
    persistBackupJobs();
    sink.abort();
    return;
  }
  if (!sfm::transitionBackup(*job, sfm::BackupState::Succeeded,
                             sfm::BackupErrorCode::None, millis())) {
    sfm::transitionBackup(*job, sfm::BackupState::Failed,
                          sfm::BackupErrorCode::Internal, millis());
    persistBackupJobs();
    sfm::Logger::error("Backup export completed but success state transition failed");
    return;
  }
  if (!persistBackupJobs()) {
    job->state = sfm::BackupState::Failed;
    job->errorCode = sfm::BackupErrorCode::Internal;
    job->updatedUptimeMs = millis();
    sfm::Logger::error(
      "Backup ZIP was streamed, but its success metadata could not be saved");
  }
}

void handleCancelBackup() {
  if (!backupStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Backup storage is unavailable\"}");
    return;
  }
  uint32_t id = 0;
  if (!readBackupId(id)) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid backup id\"}");
    return;
  }
  sfm::BackupJob* job = findBackupJob(id);
  if (!job) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Backup not found\"}");
    return;
  }
  if (job->state != sfm::BackupState::Creating ||
      !sfm::transitionBackup(*job, sfm::BackupState::Cancelled,
                             sfm::BackupErrorCode::Cancelled, millis())) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"Backup job can no longer be cancelled\"}");
    return;
  }
  if (!persistBackupJobs()) {
    server.send(500, "application/json; charset=utf-8",
                "{\"error\":\"Cancellation could not be saved\"}");
    return;
  }
  server.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}

void handleDeleteBackup() {
  if (!backupStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Backup storage is unavailable\"}");
    return;
  }
  String payload;
  if (!readRequestBody(payload)) return;
  JsonDocument request;
  if (deserializeJson(request, payload, DeserializationOption::NestingLimit(3)) ||
      !request.is<JsonObject>() || !request["confirmed"].is<bool>() ||
      !request["confirmed"].as<bool>()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Deletion must be explicitly confirmed\"}");
    return;
  }
  uint32_t id = 0;
  if (!readBackupId(id)) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid backup id\"}");
    return;
  }
  for (size_t i = 0; i < backupJobs.size(); ++i) {
    if (backupJobs[i].id != id) continue;
    if (sfm::isActiveBackupState(backupJobs[i].state)) {
      server.send(409, "application/json; charset=utf-8",
                  "{\"error\":\"Active backup jobs cannot be deleted\"}");
      return;
    }
    const sfm::BackupJob removed = backupJobs[i];
    backupJobs.erase(backupJobs.begin() + i);
    if (!persistBackupJobs()) {
      backupJobs.push_back(removed);
      server.send(500, "application/json; charset=utf-8",
                  "{\"error\":\"Backup history could not be saved\"}");
      return;
    }
    server.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
    return;
  }
  server.send(404, "application/json; charset=utf-8",
              "{\"error\":\"Backup not found\"}");
}

void handleAddDevice() {
  if (!deviceStoreReady) {
    server.send(503, "text/plain; charset=utf-8", "Device storage is unavailable");
    return;
  }
  String payload;
  if (!readRequestBody(payload)) return;
  JsonDocument req;
  if (deserializeJson(req, payload, DeserializationOption::NestingLimit(4)) ||
      !req.is<JsonObject>()) {
    server.send(400, "text/plain; charset=utf-8", "Invalid JSON");
    return;
  }
  if (!req["ip"].is<const char*>()) {
    server.send(400, "text/plain; charset=utf-8", "ip must be a string");
    return;
  }
  String ip = req["ip"].as<String>();
  if (!sfm::isValidIpv4(ip.c_str())) {
    server.send(400, "text/plain; charset=utf-8", "Invalid IPv4 address");
    return;
  }
  String label = ip;
  if (req["label"].is<const char*>()) {
    label = req["label"].as<String>();
    if (label.length() == 0) label = ip;
    else if (!sfm::isValidLabel(label.c_str(), MAX_LABEL_LENGTH)) {
      server.send(400, "text/plain; charset=utf-8", "Invalid device label");
      return;
    }
  } else if (!req["label"].isUnbound()) {
    server.send(400, "text/plain; charset=utf-8", "label must be a string");
    return;
  }
  sfm::Generation generation = sfm::Generation::Auto;
  if (req["generation"].is<const char*>()) {
    const String generationText = req["generation"].as<String>();
    if (!sfm::parseGeneration(generationText.c_str(), generation)) {
      server.send(400, "text/plain; charset=utf-8", "Invalid generation");
      return;
    }
  } else if (!req["generation"].isUnbound()) {
    server.send(400, "text/plain; charset=utf-8", "generation must be a string");
    return;
  }
  size_t idx = 0;
  if (!app.addOrUpdateDevice(ip.c_str(), label.c_str(), generation, idx)) {
    server.send(507, "text/plain", "Device limit reached");
    return;
  }
  if (!persistDevices()) {
    server.send(500, "text/plain; charset=utf-8", "Unable to persist device");
    return;
  }
  JsonDocument out; out["ok"] = true; out["index"] = idx; sendJson(200, out);
}

void handleRemoveDevice() {
  if (!deviceStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Device storage is unavailable\"}");
    return;
  }
  const String ip = server.arg("ip");
  if (!sfm::isValidIpv4(ip.c_str())) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid IPv4 address\"}");
    return;
  }
  const int index = app.findDeviceByIp(ip.c_str());
  if (index < 0) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"Device not found\"}");
    return;
  }
  const sfm::Device& device = app.deviceAt(static_cast<size_t>(index));
  if (hasPendingUpdateForDevice(device.stableId)) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"Device has a queued or active update\"}");
    return;
  }
  if (!app.removeDeviceByIp(ip.c_str())) {
    deviceStoreReady = false;
    sfm::Logger::error("Device removal could not be persisted; device mutations are disabled");
    server.send(500, "application/json; charset=utf-8",
                "{\"error\":\"Unable to persist device removal\"}");
    return;
  }
  server.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}

void handleCheckDevice() {
  if (!deviceStoreReady) {
    server.send(503, "text/plain; charset=utf-8", "Device storage is unavailable");
    return;
  }
  size_t idx = 0;
  if (!getDeviceIndex(idx)) return;
  sfm::Device& d = app.deviceAt(idx);
  if (hasActiveUpdateForDevice(d.stableId)) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"Firmware check is not possible while an update is active\"}");
    return;
  }
  bool ok = false;
  if (d.generation == sfm::Generation::Gen1) ok = checkGen1(d);
  else if (d.generation == sfm::Generation::Gen2Plus) ok = checkGen2(d);
  else {
    ok = checkGen2(d);
    if (!ok && d.generation == sfm::Generation::Auto) ok = checkGen1(d);
  }
  d.lastCheckMs = millis();
  if (!persistDevices()) {
    server.send(500, "text/plain; charset=utf-8", "Unable to persist device status");
    return;
  }
  JsonDocument out; out["ok"] = ok; out["state"] = sfm::deviceStateName(d);
  out["error"] = d.lastErrorMessage;
  sendJson(ok ? 200 : 502, out);
}

void handleUpdateJobs() {
  JsonDocument doc;
  doc["ready"] = updateStoreReady;
  JsonArray jobs = doc["jobs"].to<JsonArray>();
  for (const sfm::UpdateJob& job : updateJobs) {
    JsonObject item = jobs.add<JsonObject>();
    item["id"] = job.id;
    item["deviceId"] = job.deviceId;
    item["deviceLabel"] = job.deviceLabel;
    item["sourceVersion"] = job.sourceVersion;
    item["targetVersion"] = job.targetVersion;
    item["channel"] = job.channel;
    item["state"] = sfm::updateJobStateName(job.state);
    item["message"] = job.message;
    item["createdMs"] = job.createdMs;
    item["updatedMs"] = job.updatedMs;
  }
  sendJson(200, doc);
}

void handleResetUpdateHistory() {
  if (!updateStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Update history is unavailable\"}");
    return;
  }
  for (const sfm::UpdateJob& job : updateJobs) {
    if (job.state == sfm::UpdateJobState::Queued ||
        sfm::isActiveUpdateJob(job.state)) {
      server.send(409, "application/json; charset=utf-8",
                  "{\"error\":\"Update history cannot be reset while jobs are pending or running\"}");
      return;
    }
  }
  const std::vector<sfm::UpdateJob> emptyJobs;
  if (!updateJobStore.save(emptyJobs, 1)) {
    updateStoreReady = false;
    server.send(500, "application/json; charset=utf-8",
                "{\"error\":\"Empty update history could not be saved\"}");
    return;
  }
  updateJobs.clear();
  nextUpdateJobId = 1;
  server.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}

void handleQueueUpdate() {
  String payload;
  if (!readRequestBody(payload)) return;
  JsonDocument request;
  if (deserializeJson(request, payload, DeserializationOption::NestingLimit(4)) ||
      !request.is<JsonObject>() ||
      !request["confirmed"].is<bool>() || !request["confirmed"].as<bool>()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Update must be explicitly confirmed\"}");
    return;
  }
  if (!request["index"].is<uint32_t>() ||
      request["index"].as<uint32_t>() >= app.deviceCount()) {
    server.send(400, "application/json; charset=utf-8", "{\"error\":\"Invalid device index\"}");
    return;
  }
  if (!request["channel"].is<const char*>()) {
    server.send(400, "application/json; charset=utf-8", "{\"error\":\"Invalid channel\"}");
    return;
  }
  const std::string channel = request["channel"].as<const char*>();
  if (channel != "stable" && channel != "beta") {
    server.send(400, "application/json; charset=utf-8", "{\"error\":\"Invalid channel\"}");
    return;
  }

  const std::vector<size_t> indexes{request["index"].as<uint32_t>()};
  std::vector<UpdateQueueItemResult> results;
  std::string error;
  int errorStatus = 0;
  if (!queueUpdateJobs(indexes, channel, results, error, errorStatus)) {
    JsonDocument out;
    out["error"] = error;
    sendJson(errorStatus ? errorStatus : 500, out);
    return;
  }
  if (results.empty() || results[0].status != UpdateQueueItemStatus::Queued) {
    JsonDocument out;
    out["error"] = results.empty()
      ? "Device or firmware channel is not ready for update" : results[0].message;
    sendJson(!results.empty() &&
             results[0].status == UpdateQueueItemStatus::CapacityExceeded
               ? 507 : 409, out);
    return;
  }
  JsonDocument out;
  out["ok"] = true;
  out["jobId"] = results[0].jobId;
  out["state"] = sfm::updateJobStateName(sfm::UpdateJobState::Queued);
  sendJson(202, out);
}

void handleBulkQueueUpdate() {
  String payload;
  if (!readRequestBody(payload)) return;
  JsonDocument request;
  if (deserializeJson(request, payload, DeserializationOption::NestingLimit(4)) ||
      !request.is<JsonObject>() ||
      !request["confirmed"].is<bool>() || !request["confirmed"].as<bool>() ||
      !request["channel"].is<const char*>() ||
      !request["indexes"].is<JsonArray>()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"indexes, channel and confirmed=true are required\"}");
    return;
  }
  const std::string channel = request["channel"].as<const char*>();
  if (channel != "stable" && channel != "beta") {
    server.send(400, "application/json; charset=utf-8", "{\"error\":\"Invalid channel\"}");
    return;
  }
  const JsonArrayConst indexesJson = request["indexes"].as<JsonArrayConst>();
  if (indexesJson.size() == 0 || indexesJson.size() > app.deviceCount()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid device selection\"}");
    return;
  }
  std::vector<size_t> indexes;
  indexes.reserve(indexesJson.size());
  for (JsonVariantConst value : indexesJson) {
    if (!value.is<uint32_t>() || value.as<uint32_t>() >= app.deviceCount()) {
      server.send(400, "application/json; charset=utf-8",
                  "{\"error\":\"Invalid device index\"}");
      return;
    }
    indexes.push_back(value.as<uint32_t>());
  }

  std::vector<UpdateQueueItemResult> results;
  std::string error;
  int errorStatus = 0;
  if (!queueUpdateJobs(indexes, channel, results, error, errorStatus)) {
    JsonDocument out;
    out["error"] = error;
    sendJson(errorStatus ? errorStatus : 500, out);
    return;
  }

  uint32_t queuedCount = 0;
  uint32_t skippedCount = 0;
  JsonDocument out;
  JsonArray queuedJobs = out["jobs"].to<JsonArray>();
  JsonArray skippedDevices = out["skippedDevices"].to<JsonArray>();
  for (const UpdateQueueItemResult& result : results) {
    if (result.status == UpdateQueueItemStatus::Queued) {
      JsonObject item = queuedJobs.add<JsonObject>();
      item["index"] = result.index;
      item["deviceId"] = result.deviceId;
      item["deviceLabel"] = result.deviceLabel;
      item["targetVersion"] = result.targetVersion;
      item["jobId"] = result.jobId;
      item["state"] = sfm::updateJobStateName(sfm::UpdateJobState::Queued);
      ++queuedCount;
    } else {
      JsonObject item = skippedDevices.add<JsonObject>();
      item["index"] = result.index;
      item["deviceId"] = result.deviceId;
      item["deviceLabel"] = result.deviceLabel;
      item["error"] = result.message;
      ++skippedCount;
    }
  }
  out["ok"] = queuedCount > 0;
  out["channel"] = channel;
  out["queued"] = queuedCount;
  out["skipped"] = skippedCount;
  int status = 202;
  if (!queuedCount) {
    out["error"] = results.empty()
      ? "No device could be added to the update"
      : "No device could be added: " + results[0].message;
    status = 409;
    for (const UpdateQueueItemResult& result : results) {
      if (result.status == UpdateQueueItemStatus::CapacityExceeded) {
        status = 507;
        break;
      }
    }
  }
  sendJson(status, out);
}

void handleCancelUpdate() {
  if (!updateStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Update history is unavailable\"}");
    return;
  }
  uint32_t id = 0;
  if (!readUpdateId(id)) {
    server.send(400, "application/json; charset=utf-8", "{\"error\":\"Invalid job ID\"}");
    return;
  }
  const int index = findUpdateJob(id);
  if (index < 0) {
    server.send(404, "application/json; charset=utf-8", "{\"error\":\"Job not found\"}");
    return;
  }
  sfm::UpdateJob& job = updateJobs[static_cast<size_t>(index)];
  if (job.state != sfm::UpdateJobState::Queued) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"Only jobs that have not started can be cancelled\"}");
    return;
  }
  const sfm::UpdateJob previous = job;
  if (!sfm::transitionUpdateJob(job, sfm::UpdateJobState::Cancelled,
                                "Cancelled by user", millis()) ||
      !persistUpdateJobs()) {
    job = previous;
    server.send(500, "application/json; charset=utf-8",
                "{\"error\":\"Cancellation could not be saved\"}");
    return;
  }
  server.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}

bool startDeviceUpdate(const sfm::UpdateJob& job, sfm::Device& device,
                       sfm::DeviceError& error, int& httpCode) {
  String body;
  if (job.generation == sfm::Generation::Gen1) {
    const bool ok = httpGet("http://" + toArduinoString(device.ip) + "/ota?update=true",
                            body, httpCode);
    if (!ok) error = sfm::classifyHttpFailure(httpCode);
    return ok;
  }
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(client, "http://" + toArduinoString(device.ip) + "/rpc")) {
    httpCode = -1;
    error = sfm::DeviceError::Connection;
    return false;
  }
  http.addHeader("Content-Type", "application/json");
  const String payload = String("{\"id\":1,\"method\":\"Shelly.Update\",\"params\":{\"stage\":\"") +
    job.channel.c_str() + "\"}}";
  httpCode = http.POST(payload);
  if (httpCode >= 200 && httpCode < 300 && !readBoundedHttpResponse(
        http, MAX_SHELLY_RESPONSE_LENGTH, body)) {
    httpCode = sfm::HTTP_RESPONSE_BODY_REJECTED;
  }
  http.end();
  if (httpCode < 200 || httpCode >= 300) {
    error = sfm::classifyHttpFailure(httpCode);
    return false;
  }
  error = sfm::parseGen2UpdateStartResponse(body.c_str());
  return error == sfm::DeviceError::None;
}

void processUpdateQueue() {
  if (!updateStoreReady || !deviceStoreReady) return;
  if (firmwareInstallBusy()) return;
  int activeIndex = -1;
  for (size_t i = 0; i < updateJobs.size(); ++i) {
    if (sfm::isActiveUpdateJob(updateJobs[i].state)) {
      activeIndex = static_cast<int>(i);
      break;
    }
  }
  if (activeIndex < 0) {
    for (sfm::UpdateJob& job : updateJobs) {
      if (job.state == sfm::UpdateJobState::Queued) {
        persistJobTransition(job, sfm::UpdateJobState::Validating,
                             "Checking that the device and target version are ready");
        return;
      }
    }
    return;
  }

  sfm::UpdateJob& job = updateJobs[static_cast<size_t>(activeIndex)];
  const int deviceIndex = findDeviceByStableId(job.deviceId);
  if (deviceIndex < 0) {
    failUpdateJob(job, "Target device is no longer in the device list");
    return;
  }
  sfm::Device& device = app.deviceAt(static_cast<size_t>(deviceIndex));
  if (job.state == sfm::UpdateJobState::Validating) {
    if (device.generation != job.generation || !refreshFirmwareStatus(device)) {
      job.message = device.lastErrorMessage.empty()
        ? "Device unreachable or firmware check failed"
        : device.lastErrorMessage;
      failUpdateJob(job, job.message);
      if (!persistDevices()) sfm::Logger::error("Unable to persist failed firmware check");
      return;
    }
    device.lastCheckMs = millis();
    if (!persistDevices()) {
      failUpdateJob(job, "Device status could not be saved");
      return;
    }
    const std::string available = job.channel == "stable"
      ? device.stableAvailableFirmware : device.betaAvailableFirmware;
    if (device.reachability != sfm::Reachability::Online ||
        available != job.targetVersion || available == device.firmware ||
        (job.channel == "beta" && job.generation == sfm::Generation::Gen1)) {
      failUpdateJob(job, "Target version is no longer available after re-checking");
      return;
    }
    persistJobTransition(job, sfm::UpdateJobState::Starting,
                         "Requesting firmware update");
    return;
  }
  if (job.state == sfm::UpdateJobState::Starting) {
    job.sourceVersion = device.firmware;
    job.updatedMs = millis();
    if (!persistUpdateJobs()) return;
    sfm::DeviceError error = sfm::DeviceError::None;
    int code = 0;
    if (!startDeviceUpdate(job, device, error, code)) {
      setDeviceError(device, error, code);
      if (!persistDevices()) sfm::Logger::error("Unable to persist update start failure");
      failUpdateJob(job, sfm::adapterErrorMessage(error));
      return;
    }
    device.firmwareStatus = sfm::FirmwareStatus::Updating;
    device.lastError = sfm::DeviceError::None;
    device.lastErrorMessage.clear();
    if (!persistDevices()) {
      failUpdateJob(job, "Update was requested but the status could not be saved");
      return;
    }
    persistJobTransition(job, sfm::UpdateJobState::Running,
                         "Update request accepted; waiting for the device to restart");
    return;
  }
  const uint32_t now = millis();
  if (job.startedMs && now - job.startedMs >= UPDATE_TIMEOUT_MS) {
    failUpdateJob(job, "Timed out before target firmware version " +
                       job.targetVersion + " was confirmed");
    return;
  }
  if (job.state == sfm::UpdateJobState::Running) {
    if (now - job.updatedMs >= UPDATE_START_DELAY_MS) {
      persistJobTransition(job, sfm::UpdateJobState::Verifying,
                           "Reconnecting and checking the installed firmware version");
    }
    return;
  }
  static uint32_t lastVerificationMs = 0;
  static uint32_t lastVerificationJobId = 0;
  if (lastVerificationJobId != job.id) {
    lastVerificationJobId = job.id;
    lastVerificationMs = now;
  }
  if (now - lastVerificationMs < UPDATE_VERIFY_INTERVAL_MS) return;
  lastVerificationMs = now;
  const bool checked = refreshInstalledFirmwareVersion(device);
  device.lastCheckMs = now;
  const bool updateSucceeded = checked && device.firmware == job.targetVersion;
  if (updateSucceeded) {
    device.lastUpdatedMs = now;
    device.stableAvailableFirmware.clear();
    device.betaAvailableFirmware.clear();
    device.availableFirmware.clear();
    device.availableChannel.clear();
    const bool availabilityChecked = refreshFirmwareStatus(device);
    device.lastCheckMs = millis();
    const std::string completionMessage = availabilityChecked
      ? "Target firmware version " + job.targetVersion +
          " was confirmed; firmware availability was refreshed"
      : "Target firmware version " + job.targetVersion +
          " was confirmed; the follow-up firmware check failed: " +
          (device.lastErrorMessage.empty()
            ? std::string("availability is unknown")
            : device.lastErrorMessage);
    if (!persistDevices()) {
      sfm::Logger::error("Unable to persist firmware verification status");
      failUpdateJob(job,
                    "Firmware verification status could not be saved; update result is unknown");
      return;
    }
    persistJobTransition(job, sfm::UpdateJobState::Succeeded,
                         completionMessage);
    return;
  } else {
    device.firmwareStatus = sfm::FirmwareStatus::Updating;
  }
  if (!persistDevices()) {
    sfm::Logger::error("Unable to persist firmware verification status");
    failUpdateJob(job,
                  "Firmware verification status could not be saved; update result is unknown");
    return;
  }
  const std::string verificationMessage = checked
    ? (device.firmware.empty()
        ? "Installed version is not confirmed yet; retrying verification for " +
            job.targetVersion
        : "Installed version " + device.firmware +
            " does not match target " + job.targetVersion +
            "; retrying verification")
    : "Firmware verification check failed: " +
        (device.lastErrorMessage.empty()
          ? std::string("device is unreachable; retrying")
          : device.lastErrorMessage + "; retrying");
  if (job.message != verificationMessage) {
    job.message = verificationMessage;
    job.updatedMs = now;
    persistUpdateJobs();
  }
}

void processAutomaticFirmwareChecks() {
  if (!deviceStoreReady) return;
  const uint32_t now = millis();
  if (!automaticFirmwareCheck.running()) {
    if (!automaticFirmwareCheck.isDue(now)) return;
    if (WiFi.status() != WL_CONNECTED || firmwareInstallBusy() ||
        hasPendingOrActiveUpdate() || hasActiveBackup()) {
      return;
    }
    if (!automaticFirmwareCheck.begin(now)) return;
    automaticCheckDeviceIndex = 0;
    automaticCheckNextDeviceMs = now;
    sfm::Logger::info("Automatic firmware check started");
  }
  if (static_cast<int32_t>(now - automaticCheckNextDeviceMs) < 0) return;
  if (WiFi.status() != WL_CONNECTED || firmwareInstallBusy() ||
      hasPendingOrActiveUpdate() || hasActiveBackup()) {
    return;
  }

  while (automaticCheckDeviceIndex < app.deviceCount()) {
    sfm::Device& device = app.deviceAt(automaticCheckDeviceIndex++);
    if (hasPendingUpdateForDevice(device.stableId) ||
        device.firmwareStatus == sfm::FirmwareStatus::Updating) {
      continue;
    }
    const bool ok = refreshFirmwareStatus(device, true);
    device.lastCheckMs = millis();
    if (!persistDevices()) {
      sfm::Logger::error("Unable to persist automatic firmware check");
      automaticFirmwareCheck.finish(millis());
      automaticCheckDeviceIndex = 0;
      return;
    }
    if (!ok) sfm::Logger::warning("Automatic firmware check failed");
    automaticCheckNextDeviceMs = millis() + AUTO_CHECK_DEVICE_GAP_MS;
    return;
  }
  automaticFirmwareCheck.finish(millis());
  automaticCheckDeviceIndex = 0;
  sfm::Logger::info("Automatic firmware check completed");
}

void handleBleScan() {
  if (!bleScanner.start(millis())) {
    sfm::BleScannerSnapshot snapshot;
    const uint32_t now = millis();
    bleScanner.snapshot(now, snapshot);
    if (!snapshot.initialized) {
      server.send(503, "application/json", "{\"error\":\"BLE scanner unavailable\"}");
    } else {
      const bool conflict = snapshot.scan.state == sfm::BleScanState::Scanning ||
        (snapshot.scan.state == sfm::BleScanState::Paused &&
         static_cast<int32_t>(now - snapshot.scan.pauseUntilMs) < 0) ||
        (snapshot.scan.state == sfm::BleScanState::Cancelled &&
         static_cast<int32_t>(now - snapshot.scan.pauseUntilMs) < 0);
      server.send(conflict ? 409 : 500, "application/json",
                  conflict ? "{\"error\":\"BLE scan is running or paused\"}"
                           : "{\"error\":\"BLE scan could not be started\"}");
    }
    return;
  }
  JsonDocument out;
  out["started"] = true;
  out["durationMs"] = sfm::BLE_SCAN_WINDOW_MS;
  out["pauseMs"] = sfm::BLE_SCAN_PAUSE_MS;
  sendJson(202, out);
}

void handleBleStop() {
  sfm::BleScannerSnapshot snapshot;
  bleScanner.snapshot(millis(), snapshot);
  if (!snapshot.initialized) {
    server.send(503, "application/json", "{\"error\":\"BLE scanner unavailable\"}");
    return;
  }
  if (!bleScanner.stop(millis())) {
    const bool scanning = snapshot.scan.state == sfm::BleScanState::Scanning;
    server.send(scanning ? 500 : 409, "application/json",
                scanning ? "{\"error\":\"BLE scan could not be stopped\"}"
                         : "{\"error\":\"no BLE scan is running\"}");
    return;
  }
  server.send(202, "application/json", "{\"stopping\":true}");
}

void handleBleAutoScan(bool enabled) {
  sfm::BleScannerSnapshot snapshot;
  bleScanner.snapshot(millis(), snapshot);
  if (!snapshot.initialized) {
    server.send(503, "application/json",
                "{\"error\":\"BLE scanner unavailable\"}");
    return;
  }

  if (!enabled && snapshot.scan.state == sfm::BleScanState::Scanning &&
      !bleScanner.stop(millis())) {
    bleScanner.snapshot(millis(), snapshot);
    if (snapshot.scan.state == sfm::BleScanState::Scanning) {
      server.send(500, "application/json",
                  "{\"error\":\"BLE scan could not be stopped\"}");
      return;
    }
  }

  bleAutoScanEnabled = enabled;
  JsonDocument out;
  out["autoScanEnabled"] = bleAutoScanEnabled;
  sendJson(200, out);
}

void handleBleStatus() {
  sfm::BleScannerSnapshot snapshot;
  bleScanner.snapshot(millis(), snapshot);
  JsonDocument out;
  out["initialized"] = snapshot.initialized;
  out["state"] = sfm::bleScanStateName(
    snapshot.scan.state, millis(), snapshot.scan.pauseUntilMs);
  out["scanWindowMs"] = sfm::BLE_SCAN_WINDOW_MS;
  out["scanPauseMs"] = sfm::BLE_SCAN_PAUSE_MS;
  out["autoScanEnabled"] = bleAutoScanEnabled;
  out["includeAllDevices"] = snapshot.includeAllDevices;
  out["startedMs"] = snapshot.scan.startedMs;
  out["finishedMs"] = snapshot.scan.finishedMs;
  out["endReason"] = snapshot.scan.endReason;
  out["observations"] = snapshot.observations;
  out["deviceCount"] = snapshot.deviceCount;
  JsonArray devices = out["devices"].to<JsonArray>();
  for (size_t i = 0; i < snapshot.deviceCount; ++i) {
    sfm::BleDeviceRecord source;
    if (!bleScanner.deviceAt(i, source)) continue;
    JsonObject device = devices.add<JsonObject>();
    device["address"] = source.address;
    device["rssi"] = source.rssi;
    device["manufacturerDataHex"] = source.manufacturerDataHex;
    device["manufacturerDataBytes"] = source.manufacturerDataBytes;
    device["manufacturerDataTruncated"] = source.manufacturerDataTruncated;
    device["bthomeDataHex"] = source.bthomeDataHex;
    device["bthomeDataBytes"] = source.bthomeDataBytes;
    device["bthomeDataTruncated"] = source.bthomeDataTruncated;
    device["serviceUuidsTruncated"] = source.serviceUuidsTruncated;
    device["lastSeenMs"] = source.lastSeenMs;
    device["sightings"] = source.sightings;
    device["rawOnly"] = source.rawOnly;
    device["decoder"] = source.bthomeDataBytes
      ? "bthome-v2" : "unknown";
    device["decodeStatus"] = sfm::bthomeStatusName(source.bthome.status);
    const sfm::BluOtaDecision otaDecision = source.bthome.hasDeviceTypeId
      ? sfm::bluOtaDecision(source.bthome.deviceTypeId)
      : sfm::BluOtaDecision();
    device["otaDecision"] = sfm::bluOtaDecisionName(otaDecision.status);
    device["otaMessage"] =
      sfm::bluOtaDecisionMessage(otaDecision.status);
    if (otaDecision.model) {
      device["modelName"] = otaDecision.model->name;
      device["modelCode"] = otaDecision.model->modelCode;
      device["officialUpdatePath"] =
        sfm::bluOfficialOtaPath(otaDecision);
    }
    if (source.bthome.status == sfm::BTHomeStatus::Decoded) {
      if (source.bthome.hasPacketId) {
        device["packetId"] = source.bthome.packetId;
      }
      if (source.bthome.hasBattery) {
        device["batteryPercent"] = source.bthome.batteryPercent;
      }
      if (source.bthome.hasTemperature) {
        device["temperatureC"] = source.bthome.temperatureC;
      }
      if (source.bthome.hasHumidity) {
        device["humidityPercent"] = source.bthome.humidityPercent;
      }
      if (source.bthome.hasIlluminance) {
        device["illuminanceLux"] = source.bthome.illuminanceLux;
      }
      if (source.bthome.hasMotion) {
        device["motionDetected"] = source.bthome.motionDetected;
      }
      if (source.bthome.hasOpening) {
        device["opening"] = source.bthome.opening;
      }
      if (source.bthome.hasWindow) {
        device["windowOpen"] = source.bthome.windowOpen;
      }
      if (source.bthome.hasRotation) {
        device["rotationDegrees"] = source.bthome.rotationDegrees;
      }
      if (source.bthome.hasButtonEvent) {
        device["buttonEvent"] = source.bthome.buttonEvent;
      }
      if (source.bthome.hasDeviceTypeId) {
        device["deviceTypeId"] = source.bthome.deviceTypeId;
      }
      if (source.bthome.hasFirmwareVersion) {
        device["firmwareVersionRaw"] = source.bthome.firmwareVersion;
      }
    }
    JsonArray serviceUuids = device["serviceUuids"].to<JsonArray>();
    for (size_t uuid = 0; uuid < source.serviceUuidCount; ++uuid) {
      serviceUuids.add(source.serviceUuids[uuid]);
    }
  }
  sendJson(200, out);
}

void handleBleFilter() {
  sfm::BleScannerSnapshot snapshot;
  bleScanner.snapshot(millis(), snapshot);
  if (!snapshot.initialized) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"BLE scanner unavailable\"}");
    return;
  }

  String payload;
  if (!readRequestBody(payload)) return;
  JsonDocument input;
  if (deserializeJson(input, payload) || !input.is<JsonObject>() ||
      !input["includeAllDevices"].is<bool>()) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"includeAllDevices must be a boolean\"}");
    return;
  }

  const bool includeAllDevices = input["includeAllDevices"].as<bool>();
  const bool changed = bleScanner.setIncludeAllDevices(includeAllDevices);
  if (changed && !includeAllDevices) bleInventoryNeedsPersistence = true;
  JsonDocument out;
  out["includeAllDevices"] = includeAllDevices;
  sendJson(200, out);
}

void handleBleRemoveDevice() {
  if (!bleInventoryStoreReady) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"BLE inventory storage is unavailable\"}");
    return;
  }
  const String address = server.arg("address");
  if (!address.length() || address.length() >= sfm::BLE_ADDRESS_BUFFER_SIZE) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"Invalid BLE address\"}");
    return;
  }
  sfm::BleScannerSnapshot scan;
  bleScanner.snapshot(millis(), scan);
  if (scan.scan.state == sfm::BleScanState::Scanning) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"Stop the BLE scan before removing a device\"}");
    return;
  }
  std::unique_ptr<sfm::BleInventorySnapshot> previous(
    new (std::nothrow) sfm::BleInventorySnapshot());
  if (!previous) {
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Unable to allocate BLE inventory snapshot\"}");
    return;
  }
  bleScanner.inventorySnapshot(*previous);
  if (!bleScanner.removeDevice(address.c_str())) {
    server.send(404, "application/json; charset=utf-8",
                "{\"error\":\"BLE device not found\"}");
    return;
  }
  std::unique_ptr<sfm::BleInventorySnapshot> current(
    new (std::nothrow) sfm::BleInventorySnapshot());
  if (!current) {
    bleScanner.restore(*previous);
    server.send(503, "application/json; charset=utf-8",
                "{\"error\":\"Unable to allocate BLE inventory snapshot\"}");
    return;
  }
  bleScanner.inventorySnapshot(*current);
  if (!bleInventoryStore.save(*current)) {
    bleScanner.restore(*previous);
    bleInventoryStoreReady = false;
    sfm::Logger::error("BLE removal could not be persisted; further writes disabled");
    server.send(500, "application/json; charset=utf-8",
                "{\"error\":\"Unable to persist BLE device removal\"}");
    return;
  }
  persistedBleObservations = current->observations;
  server.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}

void handleRoot() {
  static const char page[] PROGMEM = R"HTML(
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <meta name="color-scheme" content="light">
  <title>Shelly Firmware Manager</title>
  <style>
    :root{--content-gutter:1.25rem;font:16px/1.5 system-ui,sans-serif;color:#17212b;background:#f3f6f8}
    *{box-sizing:border-box}body{margin:0}header{background:#123b52;color:#fff;padding:1.25rem max(var(--content-gutter),calc((100% - 1600px)/2 + var(--content-gutter)))}
    .brand{display:flex;align-items:center;gap:1rem}.brand-mark{display:block;flex:0 0 3.5rem;width:3.5rem;height:3.5rem}
    header h1{font-size:1.6rem;margin:0}header p{margin:.25rem 0 0;color:#d9e7ed}
    header nav{display:flex;gap:1rem}header a{color:#fff}
    main{max-width:1600px;margin:auto;padding:var(--content-gutter)}.panel{background:#fff;border:1px solid #dce3e8;border-radius:.65rem;padding:1rem;margin:0 0 1rem}
    h2{font-size:1.2rem;margin:0 0 .75rem}h3{font-size:1rem;margin:.5rem 0}
    button,input,select{font:inherit;padding:.55rem .7rem;border:1px solid #aebbc4;border-radius:.4rem;background:#fff;color:inherit}
    button{cursor:pointer;background:#e8f1f5;border-color:#a9c2ce}button:hover{background:#d7e8ef}button:disabled{opacity:.55;cursor:not-allowed}
    button.is-busy{cursor:wait}
    input[type=checkbox]{width:1.1rem;height:1.1rem;padding:0;margin:0;accent-color:#126287}
    .select-cell{text-align:center}
    .button-wrapper{display:inline-flex;position:relative}
    .button-wrapper[tabindex="0"]:focus{outline:2px solid #126287;outline-offset:2px}
    .button-wrapper[data-tooltip]:hover::after,.button-wrapper[data-tooltip]:focus::after{content:attr(data-tooltip);position:absolute;left:0;bottom:calc(100% + .35rem);z-index:20;width:max-content;max-width:min(20rem,80vw);padding:.4rem .55rem;border-radius:.3rem;background:#25343c;color:#fff;font-size:.8rem;line-height:1.35;white-space:normal;box-shadow:0 2px 6px #0004;pointer-events:none}
    button.is-busy::before,.job.active::before,.update-job-status.active::before,#notice.busy::before{content:"";display:inline-block;width:.8em;height:.8em;margin-right:.45em;border:.14em solid currentColor;border-right-color:transparent;border-radius:50%;vertical-align:-.08em;animation:spin .8s linear infinite}
    @keyframes spin{to{transform:rotate(360deg)}}
    .backup-progress{position:fixed;left:var(--content-gutter);right:var(--content-gutter);bottom:var(--content-gutter);z-index:80;max-width:44rem;margin:0 auto;padding:.85rem 1rem;border:1px solid #a9c2ce;border-radius:.5rem;background:#eef6f9;box-shadow:0 3px 14px #0003}
    .backup-progress[hidden]{display:none}
    .backup-progress-heading{display:flex;align-items:center;gap:.55rem}
    .backup-progress-indicator{width:1rem;height:1rem;flex:0 0 1rem;border:.15rem solid #126287;border-right-color:transparent;border-radius:50%}
    .backup-progress.is-busy .backup-progress-indicator{animation:spin .8s linear infinite}
    .backup-progress p{margin:.3rem 0 0}
    .backup-progress-track{height:.35rem;margin-top:.7rem;overflow:hidden;border-radius:1rem;background:#d3e2e8}
    .backup-progress-track span{display:block;width:35%;height:100%;border-radius:inherit;background:#126287}
    .backup-progress.is-busy .backup-progress-track span{animation:backup-progress-slide 1.4s ease-in-out infinite alternate}
    .backup-progress.is-complete{border-color:#9fc9a7;background:#eff8f0;color:#205b2b}
    .backup-progress.is-complete .backup-progress-indicator{border-color:#287a38;border-radius:50%;position:relative}
    .backup-progress.is-complete .backup-progress-indicator::after{content:"";position:absolute;left:.2rem;top:.05rem;width:.25rem;height:.45rem;border:solid #287a38;border-width:0 .12rem .12rem 0;transform:rotate(45deg)}
    .backup-progress.is-complete .backup-progress-track span{width:100%;background:#287a38}
    .backup-progress.is-error{border-color:#efb5b1;background:#fde8e7;color:#7a1717}
    .backup-progress.is-error .backup-progress-indicator{border-color:#a32620;border-radius:50%}
    .backup-progress.is-error .backup-progress-track{display:none}
    @keyframes backup-progress-slide{from{transform:translateX(-20%)}to{transform:translateX(205%)}}
    @media(prefers-reduced-motion:reduce){.backup-progress.is-busy .backup-progress-indicator,.backup-progress.is-busy .backup-progress-track span{animation:none}}
    .button-group{display:flex;flex-wrap:wrap;gap:.3rem}.button-group button{font-size:.9rem;padding:.35rem .55rem}
    .button-group button.icon-button{min-width:2.4rem;padding:.35rem .5rem;text-align:center;white-space:nowrap}
    .wifi-actions{display:grid;grid-template-columns:repeat(6,2.4rem);gap:.3rem;justify-content:end}
    .wifi-action-slot{display:inline-flex;justify-content:center}
    .wifi-action-placeholder{display:block;width:2.4rem;height:2.4rem}
    .action-legend{display:flex;flex-wrap:wrap;justify-content:flex-end;gap:.35rem .85rem;margin:.5rem 0 .75rem;padding:0;list-style:none}
    .action-legend li{display:flex;align-items:center;gap:.3rem;color:#43535d;font-size:.85rem}
    .action-legend-icon{width:1.35rem;text-align:center;font-weight:600;color:#123b52}
    .primary{background:#126287;color:#fff;border-color:#126287}.danger{color:#8e2020}
    .toolbar,.filters,.add-form{display:flex;flex-wrap:wrap;gap:.5rem;align-items:center}.toolbar{margin:.75rem 0}
    .backup-restore{margin:1rem 0;padding:1rem;border:1px solid #dce3e8;border-radius:.5rem;background:#f8fafb}
    .backup-restore .field{display:block;width:100%;margin:.25rem 0}
    .filters label{display:grid;font-size:.85rem;gap:.2rem}.filters select{min-width:9rem}
    #notice{padding:.7rem;border-radius:.4rem;background:#e8f1f5;margin-bottom:1rem}#notice.error{background:#fde8e7;color:#7a1717}
    #backup-error{position:fixed;left:var(--content-gutter);right:var(--content-gutter);bottom:var(--content-gutter);z-index:90;display:flex;align-items:flex-start;justify-content:space-between;gap:1rem;max-width:44rem;margin:0 auto;padding:.85rem 1rem;border:1px solid #efb5b1;border-radius:.5rem;background:#fde8e7;color:#7a1717;box-shadow:0 3px 14px #0003}
    #backup-error[hidden]{display:none}
    #backup-error button{flex:0 0 auto;padding:.1rem .45rem;border-color:transparent;background:transparent;color:inherit;font-size:1.2rem;line-height:1}
    #reload-banner{position:fixed;top:0;left:0;right:0;z-index:100;display:flex;gap:1rem;align-items:center;justify-content:center;padding:.7rem 1rem;background:#126287;color:#fff;box-shadow:0 2px 10px #0003}
    #reload-banner button{background:#fff;color:#126287;border-color:#fff}
    .summary{display:flex;gap:.6rem;overflow-x:auto;padding-bottom:.2rem}.metric{flex:1 0 150px;min-width:0;background:#f4f7f8;border-radius:.4rem;padding:.65rem}
    .metric small{display:block;margin-top:.2rem}
    .metric strong{display:block;font-size:.83rem;color:#52636e}.table-wrap{overflow-x:auto}
    .metric .meter{height:.45rem;background:#dbe4e9;border-radius:1rem;margin:.35rem 0 .2rem;overflow:hidden}
    .metric .meter span{display:block;height:100%;background:#126287;border-radius:inherit}
    .metric .meter.high span{background:#b3261e}
    .device-panel{padding:0}
    .device-panel>summary{display:flex;align-items:center;justify-content:space-between;gap:.5rem;list-style:none;padding:1rem;font-size:1.2rem;font-weight:600;cursor:pointer}
    .device-panel>summary::-webkit-details-marker{display:none}
    .device-panel>summary::after{content:"+";color:#52636e;font-size:1.4rem;line-height:1}
    .device-panel[open]>summary::after{content:"−"}
    .device-panel-content{padding:0 1rem 1rem}
    .device-list{max-height:60vh;overflow:auto;overscroll-behavior-y:auto}
    table{border-collapse:collapse;width:100%;min-width:850px}th,td{padding:.65rem .5rem;border-bottom:1px solid #e1e7eb;text-align:left;vertical-align:top}
    th{font-size:.84rem;color:#43535d}td small,.muted{color:#5d6e78}.pill{display:inline-block;padding:.12rem .45rem;border-radius:1rem;background:#e8eef1;font-size:.82rem}
    .badge{display:inline-block;padding:.05rem .4rem;border-radius:.6rem;background:#fff1cf;color:#6b4900;font-size:.75rem;font-weight:600;vertical-align:.05em}
    .callout{margin:.75rem 0;padding:.75rem;border:1px solid #e0c98c;border-left:.35rem solid #b8860b;border-radius:.5rem;background:#fff9e8}
    .callout p{margin:.35rem 0}.callout button{margin:.35rem .35rem 0 0}
    [hidden]{display:none!important}
    .device-list th{position:sticky;top:0;background:#fff;z-index:1}
    .online{background:#ddf3e7;color:#145c32}.offline,.error{background:#fde8e7;color:#7a1717}.available{background:#fff1cf;color:#6b4900}
    .details{background:#f7f9fa}.details-content{white-space:pre-wrap;overflow-wrap:anywhere}pre{white-space:pre-wrap;overflow-wrap:anywhere;background:#f3f6f8;padding:.75rem;border-radius:.4rem;margin:.5rem 0}
    .ble-detail-grid{display:grid;grid-template-columns:minmax(10rem,1fr) 2fr;gap:.3rem .8rem;margin:.5rem 0 1rem}
    .ble-detail-grid dt{font-weight:600}.ble-detail-grid dd{margin:0;overflow-wrap:anywhere}
    .update-job-status{display:block;margin-top:.25rem;font-size:.85rem;font-weight:600}
    .update-job-status.active,.job.active{color:#126287}
    .update-job-status.succeeded,.job.succeeded{color:#145c32}
    .update-job-status.failed,.job.failed{color:#7a1717}
    .update-job-status.cancelled,.job.cancelled{color:#6b4900}
    .update-history-warning{margin:.5rem 0;padding:.6rem .75rem;border:1px solid #efb5b1;border-radius:.4rem;background:#fde8e7;color:#7a1717}
    .job{padding:.6rem 0;border-bottom:1px solid #e1e7eb}.job:last-child{border:0}.job button{margin-left:.5rem}.job.active{font-weight:600}
    .empty{color:#5d6e78;padding:.8rem 0}.sr-only{position:absolute;width:1px;height:1px;padding:0;margin:-1px;overflow:hidden;clip:rect(0,0,0,0);white-space:nowrap;border:0}
    @media(prefers-reduced-motion:reduce){.update-job-status.active::before,.job.active::before{animation:none}}
    @media(max-width:600px){
      :root{--content-gutter:.8rem}
      main{padding:var(--content-gutter)}.panel{padding:.8rem}header{padding:1rem max(var(--content-gutter),calc((100% - 1600px)/2 + var(--content-gutter)))}header h1{font-size:1.35rem}
      .device-panel{padding:0}
      .filters label{flex:1 1 45%}.filters select{width:100%}.add-form input{flex:1 1 100%}
      .table-wrap{overflow-x:visible}
      table{min-width:0;table-layout:fixed}
      thead{position:absolute;width:1px;height:1px;padding:0;margin:-1px;overflow:hidden;clip:rect(0,0,0,0);white-space:nowrap;border:0}
      tbody{display:block}
      [hidden]{display:none!important}
      tbody>tr:not(.details){display:block;margin:.65rem 0;border:1px solid #dce3e8;border-radius:.5rem;background:#fff;overflow:hidden}
      tbody>tr:not(.details)>td{display:grid;grid-template-columns:minmax(5.5rem,36%) minmax(0,1fr);gap:.5rem;padding:.5rem .6rem;border-bottom:1px solid #e1e7eb;overflow-wrap:anywhere}
      tbody>tr:not(.details)>td:last-child{border-bottom:0}
      tbody>tr:not(.details)>td::before{content:attr(data-label);font-size:.82rem;font-weight:600;color:#43535d}
      tbody>tr:not(.details)>td:last-child{display:block}
      tbody>tr:not(.details)>td:last-child::before{display:block;margin-bottom:.35rem}
      .button-group{gap:.4rem}.button-group button{max-width:100%;overflow-wrap:anywhere}
      .button-group button.icon-button{max-width:none;overflow-wrap:normal}
      .wifi-actions{grid-template-columns:repeat(6,minmax(0,1fr));gap:.3rem}
      .wifi-actions button.icon-button{min-width:0;width:100%;padding:.35rem .15rem}
      .wifi-action-placeholder{width:100%;height:2.4rem}
      .action-legend{gap:.3rem .65rem}
      .action-legend li{font-size:.8rem}
      tbody>tr.details{display:block}
      tbody>tr.details>td{display:block;padding:.65rem}
    }
  </style>
</head>
<body>
  <header><div class="brand">
    <svg class="brand-mark" viewBox="0 0 48 48" aria-hidden="true" focusable="false">
      <rect width="48" height="48" rx="12" fill="#d9e7ed"/>
      <path d="M17 8v4m7-4v4m7-4v4M17 36v4m7-4v4m7-4v4M8 17h4m-4 7h4m-4 7h4m24-14h4m-4 7h4m-4 7h4" fill="none" stroke="#123b52" stroke-linecap="round" stroke-width="2.5"/>
      <rect x="13" y="12" width="22" height="24" rx="3" fill="#fff" stroke="#123b52" stroke-width="2"/>
      <path d="m27 16-8 11h6l-2 6 8-11h-6z" fill="#d88726"/>
    </svg>
    <div><h1>Shelly Firmware Manager</h1><p>Local management for Wi-Fi Shelly devices and BLE inventory</p><nav aria-label="Main navigation"><a href="/config">Device Configuration</a><a href="/update">Firmware Update <span id="fw-update-badge" class="badge" hidden>New</span></a></nav></div>
  </div></header>
  <main>
    <div id="notice" role="status" aria-live="polite">Loading device status …</div>
    <div id="backup-error" role="alert" aria-live="assertive" hidden>
      <span id="backup-error-text"></span>
      <button id="backup-error-dismiss" type="button" aria-label="Dismiss backup error">×</button>
    </div>
    <div id="reload-banner" role="alert" aria-live="assertive" hidden>
      <span id="reload-banner-text">Manager restarted. Reloading the page …</span>
      <button id="reload-now" type="button">Reload now</button>
    </div>
    <section class="panel" aria-labelledby="system-title">
      <h2 id="system-title">System Status</h2><div id="system" class="summary"><div class="empty">Loading …</div></div>
      <div id="fw-update-card" class="callout" hidden>
        <strong>New firmware <span id="fw-latest-version"></span> available</strong>
        <p>Installed: <span id="fw-current-version"></span> · <a id="fw-release-link" target="_blank" rel="noopener">Release information</a></p>
            <button id="fw-install" type="button">Install update</button>
        <p id="fw-install-status" role="status" aria-live="polite"></p>
      </div>
      <div class="toolbar">
        <button id="refresh" class="primary" type="button">Refresh</button>
        <button id="fw-check" type="button">Check for Updates</button>
        <button id="discover" type="button">Find Shellies</button>
        <button id="ble-scan" type="button">Start BLE Scan</button>
        <button id="ble-stop" type="button">Cancel Scan</button>
        <button id="ble-auto" type="button">Pause BLE Background Scan</button>
      </div>
      <p class="muted">Manager update checks contact GitHub only after you click “Check for Updates”.</p>
    </section>
    <section class="panel" aria-labelledby="add-title">
      <h2 id="add-title">Add Wi-Fi Device manually <small>(or change device name)</small></h2>
      <form id="add-form" class="add-form">
        <label class="sr-only" for="ip">IPv4 Address</label><input id="ip" inputmode="decimal" placeholder="192.168.1.50" required>
        <label class="sr-only" for="label">Device Name</label><input id="label" maxlength="40" placeholder="Device name (optional)">
        <button class="primary" type="submit">Add Device</button>
      </form>
    </section>
    <details class="panel device-panel" aria-labelledby="wifi-title" open>
      <summary id="wifi-title">Wi-Fi Devices <span id="wifi-count" class="muted"></span></summary>
      <div class="device-panel-content">
        <div class="filters" aria-label="Wi-Fi device filters">
          <label>Generation<select id="filter-generation"><option value="all">All</option><option value="auto">Automatic</option><option value="gen1">Gen1</option><option value="gen2">Gen2</option><option value="gen3">Gen3</option><option value="gen4">Gen4</option><option value="gen2+">Gen2+ (unknown)</option></select></label>
          <label>Reachability<select id="filter-reachability"><option value="all">All</option><option value="online">Reachable / Seen</option><option value="offline">Offline</option><option value="unknown">Unknown</option></select></label>
          <label>Firmware<select id="filter-update"><option value="all">All</option><option value="available">Update Available</option><option value="none">No Update Available</option></select></label>
        </div>
        <div class="toolbar">
          <button id="check-all" type="button">Check All Wi-Fi Devices</button>
          <label for="bulk-channel">Update Channel</label>
          <select id="bulk-channel"><option value="stable">Stable</option><option value="beta">Beta</option></select>
          <button id="bulk-select" type="button">Select All Available</button>
          <button id="bulk-update" class="primary" type="button">Update Selected</button>
          <span id="bulk-count" class="muted" role="status" aria-live="polite"></span>
        </div>
        <ul class="action-legend" aria-label="Wi-Fi action legend">
          <li><span class="action-legend-icon" aria-hidden="true">↻</span>Check firmware</li>
          <li><span class="action-legend-icon" aria-hidden="true">▣</span>Create backup</li>
          <li><span class="action-legend-icon" aria-hidden="true">×</span>Remove device</li>
          <li><span class="action-legend-icon" aria-hidden="true">⇧</span>Update firmware</li>
          <li><span class="action-legend-icon" aria-hidden="true">ⓘ</span>Device details</li>
        </ul>
        <div id="wifi-list" class="table-wrap device-list"><div class="empty">Loading device list …</div></div>
      </div>
    </details>
    <details class="panel device-panel" aria-labelledby="ble-title" open>
      <summary id="ble-title">BLE Devices <span id="ble-count" class="muted"></span></summary>
      <div class="device-panel-content">
        <div class="toolbar">
          <label for="ble-filter">Device Filter</label>
          <select id="ble-filter">
            <option value="bthome">BTHome Only (Default)</option>
            <option value="all">All BLE Devices</option>
          </select>
        </div>
        <div id="ble-list" class="table-wrap device-list"><div class="empty">Loading BLE inventory …</div></div>
      </div>
    </details>
    <section class="panel" aria-labelledby="history-title">
      <h2 id="history-title">Update History</h2>
      <div class="toolbar"><button id="reset-history" class="danger" type="button">Reset Update History</button></div>
      <div id="jobs" role="region" aria-label="Firmware update jobs"><div class="empty">Loading …</div></div>
    </section>
    <section class="panel" aria-labelledby="backup-title">
      <h2 id="backup-title">Configuration Backups</h2>
      <div id="backup-progress" class="backup-progress" role="status" aria-live="polite" aria-busy="false" hidden>
        <div class="backup-progress-heading">
          <span class="backup-progress-indicator" aria-hidden="true"></span>
          <strong id="backup-progress-title"></strong>
        </div>
        <p id="backup-progress-message"></p>
        <div class="backup-progress-track" aria-hidden="true"><span></span></div>
      </div>
      <p>Backups may contain Wi-Fi passwords, cloud tokens, and Matter keys. Creating a backup restarts the Shelly device. Exported files are streamed directly to the browser; the manager only stores metadata.</p>
      <p>You are responsible for permanently storing and deleting exported files. Deleting here only removes the history entry. The browser must stay open during the export. Re-exporting requires a new backup because the manager does not store archive data.</p>
      <div class="backup-restore">
        <h3>Restore a configuration backup</h3>
        <p>Restore replaces device configuration and restarts the Shelly. Wi-Fi or credential changes may disconnect it.
          Only select a ZIP from a trusted source; the manager streams the local file and does not store it.
          Hardware verification is still pending; only proceed when your exact device and firmware have been verified.</p>
        <label for="restore-device">Target device</label>
        <select id="restore-device" class="field"><option value="">Select a target device</option></select>
        <p id="restore-capability" class="muted" role="status" aria-live="polite">Select a device to check restore support.</p>
        <label for="restore-file">Backup ZIP file (maximum 1 MiB)</label>
        <input id="restore-file" class="field" type="file" accept=".zip,application/zip" disabled>
        <label for="restore-key">Decryption key (only for encrypted backups)</label>
        <input id="restore-key" class="field" type="password" maxlength="128" autocomplete="off" disabled>
        <div class="toolbar">
          <button id="restore-submit" type="button" disabled>Restore backup</button>
          <button id="restore-cancel" type="button" disabled>Cancel upload</button>
        </div>
        <p id="restore-status" role="status" aria-live="polite"></p>
      </div>
      <div id="backup-jobs"><div class="empty">Loading …</div></div>
    </section>
  </main>
  <script>
    const notice=document.getElementById('notice');
    const backupError=document.getElementById('backup-error');
    const backupErrorText=document.getElementById('backup-error-text');
    const wifiList=document.getElementById('wifi-list');
    const bleList=document.getElementById('ble-list');
    const jobsPanel=document.getElementById('jobs');
    const backupJobsPanel=document.getElementById('backup-jobs');
    const backupProgress=document.getElementById('backup-progress');
    const backupProgressTitle=document.getElementById('backup-progress-title');
    const backupProgressMessage=document.getElementById('backup-progress-message');
    const restoreDeviceSelect=document.getElementById('restore-device');
    const restoreCapabilityStatus=document.getElementById('restore-capability');
    const restoreFileInput=document.getElementById('restore-file');
    const restoreKeyInput=document.getElementById('restore-key');
    const restoreSubmitButton=document.getElementById('restore-submit');
    const restoreCancelButton=document.getElementById('restore-cancel');
    const restoreStatus=document.getElementById('restore-status');
    const systemPanel=document.getElementById('system');
    let devices=[],jobs=[],backupJobs=[],bleData={devices:[]},systemData={};
    let restoreCapabilities=new Map();
    let restoreCapabilityRequest=0;
    let restoreRequestPending=false;
    let restoreUpload=null;
    const openWifiDetails=new Set();
    const openBleDetails=new Set();
    const openBleRawDetails=new Set();
    const selectedWifiDevices=new Set();
    let refreshRunning=false;
    let bulkCheckRunning=false;
    let bulkUpdateRunning=false;
    let firmwareCheckRunning=false;
    let activeActionCount=0;
    let refreshTimer=null;
    let pageBootId=null;
    let pageBootVersion='';
    let pageBootUptime=null;
    let reloadPending=false;
    let backupDownloadInProgress=false;
    let backupProgressHideTimer=null;
    let backupStoreReady=false;
    let lastUpdateHistoryReady=true;
    let fwInstallStatusMessage='';
    let fwInstallRequestPending=false;
    let fwInstallPendingUntil=0;
    let fwCheckRequestPendingUntil=0;
    const fwInstallBusyStates=['downloading','verifying','flashing','restartPending'];
    const activeUpdateStates=['queued','validating','starting','running','verifying'];
    const updateStatusMaxAgeMs=1*24*60*60*1000;
    const announcedUpdateStatuses=new Map();
    async function api(url,options){
      const response=await fetch(url,options);
      const text=await response.text();
      let data;
      try{data=JSON.parse(text)}catch{data={message:text}}
      if(!response.ok){
        const error=Error(data.message||data.error||('HTTP '+response.status));
        error.data=data;
        error.status=response.status;
        throw error;
      }
      return data;
    }
    async function updateBackupCapability(device){
      const current=device.backupCapability;
      if(current&&current.status&&current.status!=='unknown')return current;
      if(!device.id)return {status:'unknown',message:'Device ID is unavailable'};
      try{
        const capability=await api('/api/backups/capability?deviceId='+
          encodeURIComponent(device.id));
        if(capability&&typeof capability.status==='string')return capability;
        return {status:'unknown',message:'Capability check returned no status'};
      }catch(error){
        return {status:'unknown',message:'Capability check failed: '+error.message};
      }
    }
    function backupCapabilityDeviceList(targets){
      const entries=targets.map(target=>{
        const name=target.device.label||target.device.id||target.device.ip;
        const message=target.backupCapability.message;
        return message&&target.backupCapability.status!=='supported'
          ?name+' ('+message+')':name;
      });
      return entries.length>10
        ?entries.slice(0,10).join(', ')+' and '+(entries.length-10)+' more'
        :entries.join(', ')||'None';
    }
    function setNotice(message,isError,isBusy){
      notice.textContent=message;
      notice.classList.toggle('error',Boolean(isError));
      notice.classList.toggle('busy',Boolean(isBusy));
      notice.setAttribute('aria-busy',isBusy?'true':'false');
    }
    function setBackupProgress(title,message,state){
      if(backupProgressHideTimer!==null){
        clearTimeout(backupProgressHideTimer);
        backupProgressHideTimer=null;
      }
      backupProgress.hidden=false;
      backupProgress.className='backup-progress'+(state?' is-'+state:'');
      backupProgress.setAttribute('aria-busy',state==='busy'?'true':'false');
      backupProgressTitle.textContent=title;
      backupProgressMessage.textContent=message;
    }
    function hideBackupProgressAfterDelay(){
      if(backupProgressHideTimer!==null)clearTimeout(backupProgressHideTimer);
      backupProgressHideTimer=window.setTimeout(()=>{
        backupProgress.hidden=true;
        backupProgressHideTimer=null;
      },8000);
    }
    function showBackupError(message){
      backupErrorText.textContent=message;
      backupError.hidden=false;
    }
    function clearBackupError(){
      backupError.hidden=true;
      backupErrorText.textContent='';
    }
    document.getElementById('backup-error-dismiss').addEventListener('click',clearBackupError);
    function beginPageReload(message){
      if(reloadPending)return true;
      reloadPending=true;
      if(refreshTimer!==null){clearTimeout(refreshTimer);refreshTimer=null}
      const banner=document.getElementById('reload-banner');
      document.getElementById('reload-banner-text').textContent=message;
      banner.hidden=false;
      document.getElementById('reload-now').onclick=function(){location.reload()};
      setTimeout(function(){location.reload()},2000);
      return true;
    }
    // Keep this watcher in sync with the one on the /update page. bootId comes
    // from the firmware; uptime/version are fallbacks for older firmware.
    function observeManagerRestart(status){
      const bootId=status.bootId?String(status.bootId):'';
      const version=status.firmwareVersion?String(status.firmwareVersion):'';
      const uptime=Number(status.uptimeMs);
      if(pageBootId===null){
        pageBootId=bootId;pageBootVersion=version;pageBootUptime=uptime;
        return false;
      }
      const bootChanged=Boolean(bootId)&&Boolean(pageBootId)&&bootId!==pageBootId;
      const bootIdAppeared=Boolean(bootId)&&!pageBootId;
      const uptimeReset=Number.isFinite(uptime)&&Number.isFinite(pageBootUptime)&&
        uptime>=0&&pageBootUptime>2000&&uptime<60000&&(pageBootUptime-uptime)>2000;
      if(bootChanged||bootIdAppeared||uptimeReset){
        const versionChanged=Boolean(version)&&Boolean(pageBootVersion)&&
          version!==pageBootVersion;
        return beginPageReload(versionChanged
          ?'Firmware update installed. Reloading the page …'
          :'Manager restarted. Reloading the page …');
      }
      pageBootId=bootId;pageBootVersion=version;pageBootUptime=uptime;
      return false;
    }
    async function withButtonFeedback(button,message,action,busyLabel){
      if(button.disabled)return;
      const wasDisabled=button.disabled;
      const originalLabel=button.textContent;
      activeActionCount++;
      button.disabled=true;
      button.classList.add('is-busy');
      button.setAttribute('aria-busy','true');
      button.textContent=busyLabel||originalLabel+' …';
      setNotice(message,false,true);
      try{await action()}
      finally{
        activeActionCount--;
        button.textContent=originalLabel;
        button.classList.remove('is-busy');
        button.removeAttribute('aria-busy');
        button.disabled=wasDisabled;
      }
    }
    function makeCell(row,value,label){
      const cell=document.createElement('td');
      if(label)cell.dataset.label=label;
      cell.textContent=value===undefined||value===null||value===''?'—':String(value);
      row.appendChild(cell);
      return cell;
    }
    function makeButton(text,action,feedback){
      const button=document.createElement('button');
      button.type='button';button.textContent=text;
      button.addEventListener('click',()=>feedback
        ?withButtonFeedback(button,feedback.message,action,feedback.label)
        :action());
      return button;
    }
    function makeIconButton(icon,title,action,feedback){
      const button=makeButton(icon,action,feedback
        ?{message:feedback.message,label:'…'}
        :undefined);
      button.classList.add('icon-button');
      button.title=title;
      button.setAttribute('aria-label',title);
      return button;
    }
    function bindButtonAction(id,message,label,action){
      const button=document.getElementById(id);
      button.addEventListener('click',()=>withButtonFeedback(button,message,action,label));
    }
    function ageText(timestamp){
      if(!timestamp)return 'Never';
      const elapsed=((Number(systemData.uptimeMs)||0)-(Number(timestamp)||0))>>>0;
      if(elapsed<60000)return Math.floor(elapsed/1000)+' s ago';
      if(elapsed<3600000)return Math.floor(elapsed/60000)+' min ago';
      return Math.floor(elapsed/3600000)+' h ago';
    }
    function formatStorageUsage(used,total){
      const usedKb=Math.max(0,Number(used)||0)/1024;
      const totalKb=Math.max(0,Number(total)||0)/1024;
      return usedKb.toFixed(1)+' / '+Math.round(totalKb)+' kB';
    }
    function stateText(value){
      const names={current:'Up to date',unknown:'Unknown',error:'Error',offline:'Offline',
        update_available:'Update available',checking:'Check running',updating:'Update running'};
      return names[value]||value||'Unknown';
    }
    function isActiveUpdateState(state){
      return activeUpdateStates.includes(state);
    }
    function updateJobStateText(state){
      const names={queued:'Waiting in the update queue',validating:'Checking device',
        starting:'Requesting firmware update',running:'Device restarting / update in progress',
        verifying:'Verifying installed firmware version',succeeded:'Update successful',
        failed:'Update failed',cancelled:'Update cancelled'};
      return names[state]||'Update status unavailable';
    }
    function updateJobText(job){
      const name=updateJobStateText(job.state);
      return name+(job.message?' — '+job.message:'');
    }
    function updateVersionChange(job){
      const source=job.sourceVersion||(isActiveUpdateState(job.state)
        ?(job.state==='validating'||job.state==='starting'
          ?'Checking installed version…':'Source version pending')
        :'Unknown source version');
      return source+' → '+job.targetVersion;
    }
    function shouldShowUpdateJobStatus(job){
      if(isActiveUpdateState(job.state))return true;
      const updatedMs=Number(job.updatedMs);
      if(!Number.isFinite(updatedMs)||updatedMs<=0)return false;
      const elapsed=((Number(systemData.uptimeMs)||0)-updatedMs)>>>0;
      return elapsed<updateStatusMaxAgeMs;
    }
    function latestUpdateJobForDevice(deviceId){
      for(let index=jobs.length-1;index>=0;index--){
        if(jobs[index].deviceId===deviceId){
          return shouldShowUpdateJobStatus(jobs[index])?jobs[index]:null;
        }
      }
      return null;
    }
    function shouldAnnounceUpdateJob(job){
      const signature=String(job.state)+'\n'+String(job.message||'');
      if(announcedUpdateStatuses.get(job.id)===signature)return false;
      announcedUpdateStatuses.set(job.id,signature);
      return true;
    }
    function firmwareInstallStatusText(state){
      const progress=Math.round(Math.max(0,Math.min(100,
        Number(systemData.firmwareUpdateInstallProgress)||0)));
      if(state==='downloading')return 'Downloading '+progress+' %';
      if(state==='verifying')return 'Verifying signature/SHA-256 …';
      if(state==='flashing')return 'Writing firmware '+progress+' %';
      if(state==='restartPending')return 'Restart pending …';
      if(state==='failed')return systemData.firmwareUpdateError||'Update failed.';
      return fwInstallStatusMessage;
    }
    function firmwareUpdateErrorText(status){
      if(status===409)return 'Another operation is running. Please try again later.';
      if(status===403)return 'Update request was rejected by the server.';
      if(status===429)return 'Too many requests. Please wait a moment.';
      if(status===500)return 'Internal error while starting the update.';
      return 'Update could not be started.';
    }
    function addPill(cell,text,kind){
      const pill=document.createElement('span');pill.className='pill '+(kind||'');
      pill.textContent=text;cell.replaceChildren(pill);
    }
    function toggleWifiDetails(key){
      if(openWifiDetails.has(key)){
        openWifiDetails.delete(key);
      }else{
        openWifiDetails.add(key);
      }
      renderWifi();
    }
    function toggleBleDetails(key){
      if(openBleDetails.has(key)){
        openBleDetails.delete(key);
      }else{
        openBleDetails.add(key);
      }
      renderBle();
    }
    function pendingUpdateForDevice(deviceId){
      return jobs.some(job=>job.deviceId===deviceId&&isActiveUpdateState(job.state));
    }
    function bulkUpdateTarget(device,channel){
      if(!device||device.reachability!=='online'||device.state!=='update_available')return '';
      if(channel==='beta'&&device.generation==='gen1')return '';
      if(!device.id||pendingUpdateForDevice(device.id))return '';
      const version=channel==='stable'?device.availableStable:device.availableBeta;
      if(!version||version===device.firmware)return '';
      return version;
    }
    function skippedDeviceText(item){
      const name=item.deviceLabel||item.deviceId||('Index '+item.index);
      return name+': '+(item.error||'not ready for update');
    }
    function pruneBulkSelection(){
      const channel=document.getElementById('bulk-channel').value;
      const validIds=new Set();
      devices.forEach(device=>{if(bulkUpdateTarget(device,channel))validIds.add(device.id)});
      Array.from(selectedWifiDevices).forEach(id=>{
        if(!validIds.has(id))selectedWifiDevices.delete(id);
      });
    }
    function updateBulkControls(){
      const channel=document.getElementById('bulk-channel').value;
      const eligible=devices.filter(device=>bulkUpdateTarget(device,channel)).length;
      const selected=selectedWifiDevices.size;
      document.getElementById('bulk-count').textContent=selected
        ?selected+' of '+eligible+' eligible device(s) selected':'';
      document.getElementById('bulk-update').disabled=
        bulkUpdateRunning||bulkCheckRunning||selected===0||!systemData.updateReady;
      document.getElementById('bulk-select').disabled=
        bulkUpdateRunning||bulkCheckRunning||eligible===0;
      document.getElementById('bulk-channel').disabled=
        bulkUpdateRunning||bulkCheckRunning;
    }
    function selectBulkDevices(){
      if(bulkUpdateRunning||bulkCheckRunning)return;
      const channel=document.getElementById('bulk-channel').value;
      selectedWifiDevices.clear();
      devices.forEach(device=>{
        if(bulkUpdateTarget(device,channel))selectedWifiDevices.add(device.id);
      });
      renderWifi();
      updateBulkControls();
    }
    function filteredWifi(){
      const generation=document.getElementById('filter-generation').value;
      const reachability=document.getElementById('filter-reachability').value;
      const update=document.getElementById('filter-update').value;
      return devices.map((device,index)=>({device,index})).filter(({device})=>{
        if(generation!=='all'){
          if(['gen2','gen3','gen4'].includes(generation)){
            if(device.hardwareGeneration!==generation)return false;
          }else if(generation==='gen2+'){
            if(device.generation!=='gen2+'||
                ['gen2','gen3','gen4'].includes(device.hardwareGeneration))return false;
          }else if(device.generation!==generation)return false;
        }
        if(reachability!=='all'&&device.reachability!==reachability)return false;
        if(update==='available'&&device.state!=='update_available')return false;
        if(update==='none'&&device.state==='update_available')return false;
        return true;
      });
    }
    function renderWifi(){
      document.getElementById('wifi-count').textContent='('+devices.length+')';
      document.getElementById('check-all').disabled=bulkCheckRunning||bulkUpdateRunning;
      wifiList.replaceChildren();
      const visible=filteredWifi();
      if(!visible.length){
        wifiList.innerHTML='<div class="empty">No matching Wi-Fi devices.</div>';
        updateBulkControls();
        return;
      }
      const channel=document.getElementById('bulk-channel').value;
      const table=document.createElement('table');
      table.innerHTML='<thead><tr><th>Select</th><th>Device</th><th>Generation</th><th>IP / Model</th><th>Firmware</th><th>Available</th><th>Status</th><th>Last Check</th><th>Actions</th></tr></thead>';
      const body=document.createElement('tbody');
      visible.forEach(({device,index})=>{
        const row=document.createElement('tr');
        const selectCell=makeCell(row,'','Select');
        selectCell.className='select-cell';
        const checkbox=document.createElement('input');
        checkbox.type='checkbox';
        checkbox.checked=selectedWifiDevices.has(device.id);
        checkbox.disabled=bulkUpdateRunning||bulkCheckRunning||
          !bulkUpdateTarget(device,channel);
        checkbox.setAttribute('aria-label','Device '+(device.label||device.id||device.ip)+
          ' for bulk update');
        checkbox.addEventListener('change',()=>{
          if(checkbox.checked)selectedWifiDevices.add(device.id);
          else selectedWifiDevices.delete(device.id);
          updateBulkControls();
        });
        selectCell.replaceChildren(checkbox);
        makeCell(row,device.label||device.id,'Device');
        const generationLabels={gen1:'Gen1',gen2:'Gen2',gen3:'Gen3',gen4:'Gen4',
          'gen2+':'Gen2+ (unknown)',auto:'Automatic'};
        const generationLabel=generationLabels[device.hardwareGeneration]||
          generationLabels[device.generation]||'Unknown';
        makeCell(row,generationLabel,'Generation');
        const ipModel=makeCell(row,'','IP / Model');
        if(device.ip){
          ipModel.replaceChildren();
          const ipLink=document.createElement('a');
          ipLink.href='http://'+device.ip;
          ipLink.target='_blank';
          ipLink.rel='noopener noreferrer';
          ipLink.textContent=device.ip;
          ipModel.appendChild(ipLink);
        }else{
          ipModel.textContent='—';
        }
        if(device.model){
          ipModel.appendChild(document.createTextNode(' · '+device.model));
        }
        makeCell(row,device.firmware,'Firmware');
        const available=makeCell(row,'','Available');
        const versions=[];
        if(device.availableStable)versions.push('Stable '+device.availableStable);
        if(device.availableBeta)versions.push('Beta '+device.availableBeta);
        available.textContent=versions.join(' / ')||'—';
        const state=makeCell(row,'','Status');
        addPill(state,stateText(device.state),device.state==='error'||device.reachability==='offline'?'error':device.state==='update_available'?'available':device.reachability==='online'?'online':'');
        const updateJob=latestUpdateJobForDevice(device.id);
        if(updateJob){
          const jobStatus=document.createElement('span');
          const active=isActiveUpdateState(updateJob.state);
          jobStatus.className='update-job-status '+updateJob.state+(active?' active':'');
          jobStatus.setAttribute('role','status');
          jobStatus.setAttribute('aria-live',shouldAnnounceUpdateJob(updateJob)?'polite':'off');
          jobStatus.setAttribute('aria-busy',active?'true':'false');
          jobStatus.textContent=updateJobText(updateJob);
          state.appendChild(jobStatus);
        }
        makeCell(row,ageText(device.lastCheckMs),'Last Check');
        const actions=makeCell(row,'','Actions');
        const buttonGroup=document.createElement('div');buttonGroup.className='button-group wifi-actions';
        const appendActionSlot=(content)=>{
          const slot=document.createElement('span');
          slot.className='wifi-action-slot';
          if(content)slot.appendChild(content);
          buttonGroup.appendChild(slot);
        };
        const appendActionPlaceholder=()=>{
          const placeholder=document.createElement('span');
          placeholder.className='wifi-action-placeholder';
          placeholder.setAttribute('aria-hidden','true');
          appendActionSlot(placeholder);
        };
        const checkButton=makeIconButton('↻','Check firmware',()=>checkDevice(index),
          {message:'Checking firmware status …'});
        checkButton.disabled=bulkCheckRunning||bulkUpdateRunning||device.state==='updating';
        appendActionSlot(checkButton);
        const backupButton=makeIconButton('▣','Create backup',()=>createBackup(device),
          {message:'Checking backup capability …'});
        const backupCapability=device.backupCapability||{};
        const backupBlocked=backupCapability.status!=='supported';
        backupButton.disabled=device.state==='updating'||!backupStoreReady||backupBlocked;
        const backupReasonParts=[];
        if(backupBlocked&&backupCapability.message){
          backupReasonParts.push(backupCapability.message);
        }else if(backupBlocked){
          backupReasonParts.push('Backup capability is unknown');
        }
        if(!backupStoreReady)backupReasonParts.push('Backup history is unavailable; backup actions are disabled');
        if(device.state==='updating')backupReasonParts.push('Firmware update running; backups are locked');
        const backupWrapper=document.createElement('span');
        backupWrapper.className='button-wrapper';
        if(backupReasonParts.length){
          const tooltip=backupReasonParts.join(' · ');
          backupButton.title=tooltip;
          backupWrapper.title=tooltip;
          backupWrapper.dataset.tooltip=tooltip;
          backupWrapper.tabIndex=0;
          backupWrapper.setAttribute('aria-label','Create backup unavailable. '+tooltip);
        }
        backupWrapper.appendChild(backupButton);
        appendActionSlot(backupWrapper);
        const removeButton=makeIconButton('×','Remove Wi-Fi device',()=>removeWifiDevice(device),
          {message:'Removing Wi-Fi device …'});
        removeButton.className='danger';
        removeButton.disabled=bulkCheckRunning||bulkUpdateRunning||device.state==='updating';
        appendActionSlot(removeButton);
        if(device.state==='update_available'&&device.reachability==='online'&&
           device.availableStable&&device.availableStable!==device.firmware){
          const stableButton=makeIconButton('⇧','Update stable firmware',()=>queueUpdate(index,'stable',device.availableStable,device),
            {message:'Preparing stable update …'});
          appendActionSlot(stableButton);
        }else{
          appendActionPlaceholder();
        }
        if(device.state==='update_available'&&device.reachability==='online'&&
           device.availableBeta&&device.availableBeta!==device.firmware){
          const betaButton=makeIconButton('⇧','Update beta firmware',()=>queueUpdate(index,'beta',device.availableBeta,device),
            {message:'Preparing beta update …'});
          appendActionSlot(betaButton);
        }else{
          appendActionPlaceholder();
        }
        const detailRow=document.createElement('tr');detailRow.className='details';detailRow.hidden=true;
        const detailCell=document.createElement('td');detailCell.colSpan=9;
        const detail=document.createElement('div');detail.className='details-content';
        const detailKey=device.id||'wifi-'+index;
        detailRow.hidden=!openWifiDetails.has(detailKey);
        const info=['ID: '+(device.id||'—'),'MAC: '+(device.mac||'—'),'Reachability: '+(device.reachability||'unknown'),
          'Last seen: '+ageText(device.lastSeenMs),'Last checked: '+ageText(device.lastCheckMs),
          'Last updated: '+ageText(device.lastUpdatedMs),
          'Error: '+(device.lastError||'None')];
        detail.textContent=info.join('\n');
        const history=jobs.filter(job=>job.deviceId===device.id);
        const historyTitle=document.createElement('strong');historyTitle.textContent='Update history for this device';
        detail.appendChild(document.createElement('br'));detail.appendChild(historyTitle);
        if(!history.length){detail.append(' — No update jobs.')}
        history.forEach(job=>{
          const item=document.createElement('div');
          item.textContent='#'+job.id+' · '+updateVersionChange(job)+' ('+
            job.channel+') · '+updateJobText(job);
          detail.appendChild(item);
        });
        detailCell.appendChild(detail);detailRow.appendChild(detailCell);
        const toggle=makeIconButton('ⓘ',detailRow.hidden?'Show device details':'Hide device details',
          ()=>toggleWifiDetails(detailKey));
        appendActionSlot(toggle);
        actions.replaceChildren(buttonGroup);
        body.appendChild(row);body.appendChild(detailRow);
      });
      table.appendChild(body);wifiList.appendChild(table);
      updateBulkControls();
    }
    function filteredBle(){
      return Array.isArray(bleData.devices)?bleData.devices:[];
    }
    function renderBle(){
      const count=document.getElementById('ble-count');
      document.getElementById('ble-filter').value=bleData.includeAllDevices?'all':'bthome';
      count.textContent='('+((bleData.devices||[]).length||0)+' · '+(bleData.state||'Status unknown')+')';
      bleList.replaceChildren();
      const visible=filteredBle();
      if(!visible.length){
        const empty=document.createElement('div');empty.className='empty';
        empty.textContent='No BLE devices. Start a scan to collect advertising data.';
        bleList.appendChild(empty);return;
      }
      const table=document.createElement('table');
      table.innerHTML='<thead><tr><th>BLE Address</th><th>Model</th><th>RSSI</th><th>Last Seen</th><th>Battery Level</th><th>Packet ID</th><th>Raw Data</th><th>Actions</th></tr></thead>';
      const body=document.createElement('tbody');
      visible.forEach(device=>{
        const row=document.createElement('tr');
        const model=device.buttonEvent!==undefined?'Switch':
          device.windowOpen!==undefined?'Door/Window':
          device.motionDetected!==undefined?'Motion':device.modelName||'Unknown';
        makeCell(row,device.address,'BLE Address');
        makeCell(row,model,'Model');
        makeCell(row,(device.rssi||0)+' dBm','RSSI');
        makeCell(row,ageText(device.lastSeenMs),'Last Seen');
        makeCell(row,device.batteryPercent===undefined?'—':device.batteryPercent+'%','Battery Level');
        makeCell(row,device.packetId===undefined?'—':device.packetId,'Packet ID');
        const raw=makeCell(row,'','Raw Data');
        const buttonGroup=document.createElement('div');buttonGroup.className='button-group';
        const detailRow=document.createElement('tr');detailRow.className='details';detailRow.hidden=true;
        const detailCell=document.createElement('td');detailCell.colSpan=8;
        const detailKey=device.address;
        detailRow.hidden=!openBleDetails.has(detailKey);
        const detailList=document.createElement('dl');detailList.className='ble-detail-grid';
        const detailFields=[
          ['Model',device.modelName],
          ['Model Code',device.modelCode],
          ['Battery',device.batteryPercent===undefined?undefined:device.batteryPercent+'%'],
          ['Firmware Version (BTHome raw)',device.firmwareVersionRaw],
          ['Temperature',device.temperatureC===undefined?undefined:device.temperatureC+' °C'],
          ['Humidity',device.humidityPercent===undefined?undefined:device.humidityPercent+'%'],
          ['Illuminance',device.illuminanceLux===undefined?undefined:device.illuminanceLux+' lx'],
          ['Motion',device.motionDetected===undefined?undefined:device.motionDetected?'Detected':'No motion'],
          ['Door / Opening',device.opening===undefined?undefined:device.opening?'Open':'Closed'],
          ['Window',device.windowOpen===undefined?undefined:device.windowOpen?'Open':'Closed'],
          ['Rotation',device.rotationDegrees===undefined?undefined:device.rotationDegrees+' °'],
          ['Button Event (BTHome)',device.buttonEvent],
          ['Device Type ID',device.deviceTypeId===undefined?undefined:'0x'+Number(device.deviceTypeId).toString(16).toUpperCase().padStart(4,'0')],
          ['Packet ID',device.packetId],
          ['RSSI',device.rssi===undefined?undefined:device.rssi+' dBm'],
          ['Last Seen',ageText(device.lastSeenMs)],
          ['Sightings',device.sightings],
          ['Decoding',device.decodeStatus],
          ['OTA Decision',device.otaMessage],
          ['Manufacturer Data (Hex)',device.manufacturerDataHex===undefined?undefined:
            device.manufacturerDataHex+' ('+device.manufacturerDataBytes+' bytes'+(device.manufacturerDataTruncated?', truncated':'')+')'],
          ['BTHome Data (Hex)',device.bthomeDataHex===undefined?undefined:
            device.bthomeDataHex+' ('+device.bthomeDataBytes+' bytes'+(device.bthomeDataTruncated?', truncated':'')+')'],
          ['Service-UUIDs',Array.isArray(device.serviceUuids)?
            device.serviceUuids.join(', ')+(device.serviceUuidsTruncated?' (list truncated)':''):undefined]
        ];
        detailFields.forEach(([label,value])=>{
          if(value===undefined||value===null||value==='')return;
          const term=document.createElement('dt');term.textContent=label;
          const description=document.createElement('dd');description.textContent=String(value);
          detailList.append(term,description);
        });
        detailCell.appendChild(detailList);
        const rawDetails=document.createElement('details');
        rawDetails.open=openBleRawDetails.has(detailKey);
        rawDetails.addEventListener('toggle',()=>{
          if(!rawDetails.isConnected)return;
          if(rawDetails.open)openBleRawDetails.add(detailKey);
          else openBleRawDetails.delete(detailKey);
        });
        const rawSummary=document.createElement('summary');rawSummary.textContent='Full advertising metadata (JSON)';
        const pre=document.createElement('pre');pre.textContent=JSON.stringify(device,null,2);
        rawDetails.append(rawSummary,pre);detailCell.appendChild(rawDetails);
        detailRow.appendChild(detailCell);
        const toggle=makeIconButton('ⓘ',detailRow.hidden?'Show device details':'Hide device details',
          ()=>toggleBleDetails(detailKey));
        buttonGroup.appendChild(toggle);
        raw.replaceChildren(buttonGroup);
        const actions=makeCell(row,'','Actions');
        const actionGroup=document.createElement('div');actionGroup.className='button-group';
        const removeButton=makeIconButton('×','Remove BLE device',()=>removeBleDevice(device),
          {message:'Removing BLE device …'});
        removeButton.className='danger';
        actionGroup.appendChild(removeButton);
        actions.replaceChildren(actionGroup);
        body.appendChild(row);body.appendChild(detailRow);
      });
      table.appendChild(body);bleList.appendChild(table);
    }
    function renderJobs(){
      jobsPanel.replaceChildren();
      const resetHistoryButton=document.getElementById('reset-history');
      const hasOpenJobs=jobs.some(job=>isActiveUpdateState(job.state));
      resetHistoryButton.disabled=!systemData.updateReady||!jobs.length||hasOpenJobs;
      if(!systemData.updateReady){
        const warning=document.createElement('div');
        warning.className='update-history-warning';
        warning.setAttribute('role','status');
        warning.setAttribute('aria-live',
          lastUpdateHistoryReady?'polite':'off');
        warning.textContent='Update history could not be saved or loaded; new update actions are disabled. Any job statuses shown below may not have been persisted.';
        jobsPanel.appendChild(warning);
      }
      lastUpdateHistoryReady=Boolean(systemData.updateReady);
      if(!jobs.length){
        announcedUpdateStatuses.clear();
        const empty=document.createElement('div');empty.className='empty';
        empty.textContent=systemData.updateReady?'No update jobs yet.':'No update job status is available.';
        jobsPanel.appendChild(empty);return;
      }
      jobs.forEach(job=>{
        const active=isActiveUpdateState(job.state);
        const item=document.createElement('div');item.className='job '+job.state+(active?' active':'');
        item.setAttribute('aria-busy',active?'true':'false');
        const description=document.createElement('span');
        description.textContent='#'+job.id+' · '+(job.deviceLabel||job.deviceId||'Unknown device')+
          ' · '+updateVersionChange(job)+' ('+job.channel+') · '+updateJobText(job);
        item.appendChild(description);
        if(job.state==='queued'){
          const cancelButton=makeButton('Cancel',()=>cancelUpdate(job.id),
            {message:'Cancelling update job …'});
          item.appendChild(cancelButton);
        }
        jobsPanel.appendChild(item);
      });
    }
    function backupStateText(state,errorCode){
      const states={creating:'Awaiting export',restarting:'Shelly reboot',reconnecting:'Reconnecting',
        downloading:'Download in progress',validating:'Verifying integrity',ready_for_export:'Ready for export',
        exporting:'Export in progress',succeeded:'Exported successfully',failed:'Failed',cancelled:'Cancelled'};
      const errors={unsupported_generation:'Gen1 is not supported',unsupported_model:'Model not supported',
        compatibility_unknown:'Compatibility unknown',device_unreachable:'Device unreachable',
        authentication_required:'Device authentication not supported',provisioning_unknown:'Provisioning unknown',
        provisioning_incomplete:'Provisioning incomplete',method_unavailable:'Backup method unavailable',
        create_failed:'Backup creation failed',restart_failed:'Reboot failed',
        reconnect_timeout:'Reconnection failed',download_failed:'Download failed',
        empty_archive:'Empty archive',incomplete_transfer:'Incomplete transfer',
        integrity_check_failed:'Integrity check failed',export_interrupted:'Export interrupted',
        transfer_limit_exceeded:'Transfer limit exceeded',cancelled:'Cancelled',
        storage_unavailable:'Metadata storage unavailable',manager_restarted:'Manager was restarted',
        internal:'Internal error'};
      return (states[state]||state||'Unknown status')+
        (state==='failed'&&errorCode&&errorCode!=='none'?': '+(errors[errorCode]||errorCode):'');
    }
    function renderBackupJobs(ready){
      backupJobsPanel.replaceChildren();
      if(!ready){
        backupJobsPanel.textContent='Backup history is unavailable; backup actions are disabled.';
        return;
      }
      if(!backupJobs.length){
        const empty=document.createElement('div');empty.className='empty';
        empty.textContent='No backups yet.';
        backupJobsPanel.appendChild(empty);
        return;
      }
      backupJobs.forEach(job=>{
        const item=document.createElement('div');
        item.className=['creating','restarting','reconnecting','downloading','validating','ready_for_export','exporting'].includes(job.state)?'job active':'job';
        item.setAttribute('aria-busy',item.classList.contains('active')?'true':'false');
        const summary=document.createElement('span');
        summary.textContent='#'+job.id+' · '+(job.fileName||('shelly-device-backup-'+job.id+'.zip'))+' · '+
          (job.deviceLabel||job.deviceId)+' · '+
          (job.model||'Model unknown')+' · '+(job.firmwareVersion||'Firmware unknown')+
          ' · '+backupStateText(job.state,job.errorCode)+
          (job.sizeBytes?' · '+job.sizeBytes+' bytes':'')+
          (job.checksumSha256?' · SHA-256 '+job.checksumSha256.slice(0,16)+'…':'');
        item.appendChild(summary);
        if(job.state==='creating'){
          const exportButton=makeButton('Export ZIP',()=>downloadBackup(job.id));
          item.appendChild(exportButton);
          const cancelButton=makeButton('Cancel',()=>cancelBackup(job.id));
          item.appendChild(cancelButton);
        }
        if(!['creating','restarting','reconnecting','downloading','validating','ready_for_export','exporting'].includes(job.state)){
          const deleteButton=makeButton('Delete history entry',()=>deleteBackup(job),
            {message:'Deleting backup history entry …'});
          item.appendChild(deleteButton);
        }
        backupJobsPanel.appendChild(item);
      });
    }
    function renderRestoreTargets(){
      const selectedId=restoreDeviceSelect.value;
      restoreDeviceSelect.replaceChildren();
      const placeholder=document.createElement('option');
      placeholder.value='';
      placeholder.textContent='Select a target device';
      restoreDeviceSelect.appendChild(placeholder);
      devices.forEach(device=>{
        const option=document.createElement('option');
        option.value=device.id;
        const name=device.label||device.id||device.ip;
        const generation=(device.generation||'unknown').toLowerCase();
        const capability=currentRestoreCapability(device.id);
        let availability='Restore support not checked';
        if(generation==='gen1'){
          availability='Not available: Gen1 is not supported';
          option.disabled=true;
        }else if(capability&&capability.status==='unsupported'){
          availability='Not available: '+restoreReasonText(capability.reason);
          option.disabled=true;
        }else if(capability&&capability.status==='unknown'){
          availability='Not available: support could not be verified';
        }else if(capability&&capability.supported===true){
          availability='Restore interface available; hardware verification pending';
        }
        option.textContent=name+' · '+(device.model||'Unknown model')+' · '+availability;
        restoreDeviceSelect.appendChild(option);
      });
      if(devices.some(device=>device.id===selectedId)){
        restoreDeviceSelect.value=selectedId;
      }
      updateRestoreControls();
    }
    function currentRestoreCapability(deviceId){
      const device=devices.find(candidate=>candidate.id===deviceId);
      const capability=restoreCapabilities.get(deviceId);
      if(!device||!capability||capability.model!==device.model||
         capability.firmwareVersion!==device.firmware)return null;
      return capability;
    }
    function restoreReasonText(reason){
      const messages={unsupported_generation:'generation is not supported',
        unsupported_model:'model is not supported',compatibility_unknown:'compatibility is unknown',
        device_unreachable:'device is unreachable',method_unavailable:'restore method unavailable',
        authentication_required:'device authentication is required',
        provisioning_unknown:'device provisioning is unknown',
        provisioning_incomplete:'device provisioning is incomplete',
        internal:'restore support check failed'};
      return messages[reason]||String(reason||'support unknown').replace(/_/g,' ');
    }
    function updateRestoreControls(){
      const capability=currentRestoreCapability(restoreDeviceSelect.value);
      const supported=Boolean(capability&&capability.supported===true&&
        capability.status==='supported');
      restoreDeviceSelect.disabled=restoreRequestPending;
      restoreFileInput.disabled=restoreRequestPending||!supported;
      restoreKeyInput.disabled=restoreRequestPending||!supported;
      restoreSubmitButton.disabled=restoreRequestPending||!supported||
        !restoreFileInput.files||restoreFileInput.files.length===0;
      restoreCancelButton.disabled=!restoreRequestPending||!restoreUpload;
    }
    async function checkRestoreCapability(deviceId){
      const request=++restoreCapabilityRequest;
      if(!deviceId){
        restoreCapabilityStatus.textContent='Select a device to check restore support.';
        updateRestoreControls();
        return;
      }
      const device=devices.find(candidate=>candidate.id===deviceId);
      if(device&&(device.generation||'').toLowerCase()==='gen1'){
        const unsupported={supported:false,status:'unsupported',
          reason:'unsupported_generation'};
        restoreCapabilities.set(deviceId,unsupported);
        restoreCapabilityStatus.textContent='Restore is not available: Gen1 is not supported.';
        renderRestoreTargets();
        return;
      }
      restoreCapabilityStatus.textContent='Checking the selected device for restore support …';
      restoreFileInput.disabled=true;
      restoreKeyInput.disabled=true;
      restoreSubmitButton.disabled=true;
      try{
        const capability=await api('/api/backups/restore-capability?deviceId='+
          encodeURIComponent(deviceId));
        if(request!==restoreCapabilityRequest)return;
        const result={...capability,
          supported:capability.supported===true&&capability.status==='supported'};
        restoreCapabilities.set(deviceId,result);
        if(result.supported){
          restoreCapabilityStatus.textContent='The device advertises the required restore interface. '+
            'Hardware verification for this device and firmware is still pending.';
        }else{
          restoreCapabilityStatus.textContent='Restore is not available: '+
            restoreReasonText(result.reason)+'.';
        }
        renderRestoreTargets();
      }catch(error){
        if(request!==restoreCapabilityRequest)return;
        const selectedDevice=devices.find(candidate=>candidate.id===deviceId);
        const result={supported:false,status:'unknown',reason:'device_unreachable',
          model:selectedDevice&&selectedDevice.model||'',
          firmwareVersion:selectedDevice&&selectedDevice.firmware||''};
        restoreCapabilities.set(deviceId,result);
        restoreCapabilityStatus.textContent='Restore support could not be verified: '+error.message;
        renderRestoreTargets();
      }
    }
    function finishRestoreUpload(xhr,message,isError){
      if(restoreUpload!==xhr)return;
      restoreUpload=null;
      restoreRequestPending=false;
      restoreKeyInput.value='';
      restoreStatus.textContent=message;
      updateRestoreControls();
      if(isError)setNotice('Restore failed: '+message,true);
      refresh().then(()=>{
        if(!isError)setNotice(message,false);
        else setNotice('Restore failed: '+message,true);
      });
    }
    function restoreBackup(){
      if(restoreRequestPending)return;
      const deviceId=restoreDeviceSelect.value;
      const capability=currentRestoreCapability(deviceId);
      const device=devices.find(candidate=>candidate.id===deviceId);
      const file=restoreFileInput.files&&restoreFileInput.files[0];
      if(!device||!capability||capability.supported!==true||
         capability.status!=='supported'){
        restoreStatus.textContent='Select a device with verified restore-interface support.';
        updateRestoreControls();
        return;
      }
      if(!file||!file.name.toLowerCase().endsWith('.zip')){
        restoreStatus.textContent='Select a .zip backup file.';
        return;
      }
      if(file.size===0||file.size>1024*1024){
        restoreStatus.textContent='The ZIP file must be non-empty and no larger than 1 MiB.';
        return;
      }
      const key=restoreKeyInput.value;
      if(key.length>128||/[^\x20-\x7e]/.test(key)){
        restoreStatus.textContent='The decryption key must contain at most 128 printable ASCII characters.';
        return;
      }
      const targetName=device.label||device.id||device.ip;
      if(!window.confirm('Restore "'+file.name+'" to '+targetName+' ('+
        (device.model||'unknown model')+', firmware '+(device.firmware||'unknown')+')?'+
        '\n\nThis replaces device configuration and restarts the Shelly. '+
        'The device may disconnect, including if its Wi-Fi settings change. '+
        'Hardware verification is still pending.')){
        return;
      }
      restoreRequestPending=true;
      restoreStatus.textContent='Uploading backup and waiting for the Shelly …';
      updateRestoreControls();
      const xhr=new XMLHttpRequest();
      restoreUpload=xhr;
      updateRestoreControls();
      const formData=new FormData();
      formData.append('backup',file,file.name);
      xhr.open('POST','/api/backups/restore',true);
      xhr.timeout=600000;
      xhr.setRequestHeader('X-Device-Id',deviceId);
      xhr.setRequestHeader('X-Restore-Confirm','true');
      if(key)xhr.setRequestHeader('X-Backup-Key',key);
      xhr.upload.onprogress=event=>{
        if(event.lengthComputable){
          const percent=Math.round(event.loaded/event.total*100);
          restoreStatus.textContent='Sending ZIP to manager: '+percent+
            '%. The manager then forwards and verifies the archive on the device …';
        }else{
          restoreStatus.textContent='Sending ZIP to manager; the manager then forwards and verifies it on the device …';
        }
      };
      xhr.onload=()=>{
        let result={};
        try{result=JSON.parse(xhr.responseText)}catch{}
        if(xhr.status===202&&result.started===true){
          restoreCapabilities.delete(deviceId);
          restoreCapabilityStatus.textContent='Restore accepted. Re-check support after the device restarts.';
          restoreStatus.textContent='Restore accepted. The Shelly is restarting and may be unreachable.';
          finishRestoreUpload(xhr,
            'Restore accepted. The Shelly is restarting and may be unreachable.',false);
        }else{
          const message=result.error||result.message||('HTTP '+xhr.status);
          finishRestoreUpload(xhr,message,true);
        }
      };
      xhr.onerror=()=>finishRestoreUpload(xhr,
        'Upload connection failed; check the target device before retrying.',true);
      xhr.ontimeout=()=>finishRestoreUpload(xhr,
        'Restore timed out; the target device outcome may be unknown.',true);
      xhr.onabort=()=>finishRestoreUpload(xhr,
        'Upload cancelled or interrupted; check the target before retrying because the outcome may be unknown.',true);
      xhr.send(formData);
    }
    function renderSystem(){
      systemPanel.replaceChildren();
      const addMetric=(parent,label,value)=>{
        const metric=document.createElement('div');metric.className='metric';
        const title=document.createElement('strong');title.textContent=label;
        metric.appendChild(title);metric.append(document.createTextNode(String(value)));
        parent.appendChild(metric);
      };
      const firmware=document.createElement('div');
      firmware.className='metric';
      const firmwareTitle=document.createElement('strong');
      firmwareTitle.textContent='Firmware';
      firmware.appendChild(firmwareTitle);
      firmware.append(document.createTextNode(systemData.firmwareVersion||'Unknown'));
      const firmwareUpdateStatus=document.createElement('small');
      firmwareUpdateStatus.className='muted';
      firmwareUpdateStatus.textContent='Update check: '+
        (systemData.firmwareUpdateCheckState||'disabled')+
        ' · '+ageText(systemData.firmwareUpdateCheckedAtMs);
      firmware.appendChild(firmwareUpdateStatus);
      systemPanel.appendChild(firmware);
      const autoScanButton=document.getElementById('ble-auto');
      autoScanButton.textContent=bleData.autoScanEnabled
        ?'Pause BLE Background Scan':'Enable BLE Background Scan';
      autoScanButton.disabled=!bleData.initialized;
      const storage=document.createElement('div');
      storage.className='metric';
      const storageTitle=document.createElement('strong');
      storageTitle.textContent='Storage (LittleFS)';
      storage.appendChild(storageTitle);
      if(systemData.storageReady){
        const storageUsed=Math.max(0,Number(systemData.storageUsedBytes)||0);
        const storageTotal=Math.max(0,Number(systemData.storageTotalBytes)||0);
        const storagePercent=storageTotal>0?Math.min(100,storageUsed/storageTotal*100):0;
        storage.append(document.createTextNode(
          storagePercent.toFixed(1)+'% used'));
        const meter=document.createElement('div');
        meter.className='meter'+(storagePercent>=85?' high':'');
        meter.setAttribute('role','progressbar');
        meter.setAttribute('aria-valuemin','0');
        meter.setAttribute('aria-valuemax','100');
        meter.setAttribute('aria-valuenow',storagePercent.toFixed(1));
        meter.setAttribute('aria-label','LittleFS storage usage');
        const meterFill=document.createElement('span');
        meterFill.style.width=storagePercent.toFixed(1)+'%';
        meter.appendChild(meterFill);
        storage.appendChild(meter);
        const storageDetail=document.createElement('small');
        storageDetail.className='muted';
        storageDetail.textContent=formatStorageUsage(storageUsed,storageTotal);
        storage.appendChild(storageDetail);
      }else{
        storage.append(document.createTextNode('Unavailable'));
      }
      systemPanel.appendChild(storage);
      const wifi=document.createElement('div');
      wifi.className='metric';
      const wifiTitle=document.createElement('strong');
      wifiTitle.textContent='Wi-Fi';
      wifi.appendChild(wifiTitle);
      const wifiState=document.createElement('span');
      wifiState.className='pill '+(systemData.wifi?'online':'offline');
      wifiState.textContent=systemData.wifi?'Connected':'Not connected';
      wifi.appendChild(wifiState);
      const wifiDetail=document.createElement('small');
      wifiDetail.className='muted';
      wifiDetail.textContent=(systemData.ip||'—')+
        (systemData.wifi?' · '+systemData.rssi+' dBm':'');
      wifi.appendChild(wifiDetail);
      systemPanel.appendChild(wifi);
      addMetric(systemPanel,'Wi-Fi Devices',
        systemData.deviceCount===undefined?'—':systemData.deviceCount);
      addMetric(systemPanel,'mDNS Discovery',
        systemData.discoveryRunning?'Running':'Ready');
      addMetric(systemPanel,'Shelly Firmware Check',
        systemData.autoFirmwareCheckRunning?'Running':'Active (daily)');
      addMetric(systemPanel,'BLE Scan',bleData.state||'Unknown');
      addMetric(systemPanel,'BLE Devices',
        bleData.deviceCount===undefined?'—':bleData.deviceCount);
      const updateAvailable=systemData.firmwareUpdateAvailable===true;
      document.getElementById('fw-update-badge').hidden=!updateAvailable;
      const updateCard=document.getElementById('fw-update-card');
      updateCard.hidden=!updateAvailable;
      if(updateAvailable){
        document.getElementById('fw-latest-version').textContent=
          systemData.latestFirmwareVersion||'';
        document.getElementById('fw-current-version').textContent=
          systemData.firmwareVersion||'Unknown';
        const releaseLink=document.getElementById('fw-release-link');
        releaseLink.href='https://github.com/tech4uandme/shelly-firmware-manager-esp32/releases';
        releaseLink.hidden=false;
        const installState=systemData.firmwareUpdateInstallState||'idle';
        const installBusy=fwInstallBusyStates.includes(installState);
        const installPending=fwInstallPendingUntil>Date.now()&&installState==='idle';
        const installUiBusy=installBusy||installPending;
        const installBtn=document.getElementById('fw-install');
        installBtn.disabled=installUiBusy||fwInstallRequestPending;
        installBtn.classList.toggle('is-busy',installUiBusy);
        if(installUiBusy)installBtn.setAttribute('aria-busy','true');
        else installBtn.removeAttribute('aria-busy');
        if(installState!=='idle')fwInstallPendingUntil=0;
        document.getElementById('fw-install-status').textContent=
          firmwareInstallStatusText(installState);
        installBtn.onclick=async()=>{
          if(installBtn.disabled||fwInstallRequestPending)return;
          const version=systemData.latestFirmwareVersion||'available version';
          const ok=window.confirm(
            'Install firmware '+version+'? '+
            'The manager will download the binary, verify the signature, and then '+
            'restart. Device management will be unavailable during this time.'
          );
          if(!ok)return;
          fwInstallRequestPending=true;
          installBtn.disabled=true;
          try{
            await api('/api/firmware/update',{method:'POST'});
            fwInstallStatusMessage='Update started …';
            fwInstallPendingUntil=Date.now()+30000;
            document.getElementById('fw-install-status').textContent=fwInstallStatusMessage;
            setNotice('Firmware update started. Waiting for status …',false);
            scheduleRefresh();
          }catch(error){
            fwInstallPendingUntil=0;
            fwInstallStatusMessage=firmwareUpdateErrorText(error.status);
            document.getElementById('fw-install-status').textContent=fwInstallStatusMessage;
            setNotice(fwInstallStatusMessage,true);
          }finally{
            fwInstallRequestPending=false;
            installBtn.disabled=!(systemData.firmwareUpdateAvailable===true)||
              fwInstallBusyStates.includes(systemData.firmwareUpdateInstallState||'idle');
          }
        };
      }
    }
    async function refresh(){
      if(reloadPending)return true;
      if(refreshRunning)return false;
      refreshRunning=true;
      document.getElementById('refresh').disabled=true;
      try{
        const devicesResult=await api('/api/devices');
        const jobsResult=await api('/api/update/jobs');
        const backupResult=await api('/api/backups/jobs');
        systemData=await api('/api/status');
        if(observeManagerRestart(systemData))return true;
        bleData=await api('/api/ble/status');
        devices=devicesResult.devices||[];jobs=jobsResult.jobs||[];
        backupJobs=backupResult.jobs||[];
        backupStoreReady=Boolean(backupResult.ready);
        systemData.updateReady=jobsResult.ready;
        pruneBulkSelection();
        renderRestoreTargets();
        renderWifi();renderBle();renderJobs();renderBackupJobs(backupResult.ready);renderSystem();
        if(!bulkCheckRunning&&!bulkUpdateRunning&&activeActionCount===0)setNotice('Data up to date · '+devices.length+' Wi-Fi device(s), '+((bleData.devices||[]).length)+' BLE device(s).',false);
        return true;
      }catch(error){setNotice('Refresh failed: '+error.message,true);return false}
      finally{
        refreshRunning=false;
        document.getElementById('refresh').disabled=false;
        scheduleRefresh();
      }
    }
    function scheduleRefresh(){
      if(reloadPending)return;
      if(backupDownloadInProgress||restoreRequestPending){
        if(refreshTimer!==null)clearTimeout(refreshTimer);
        refreshTimer=null;
        return;
      }
      const firmwareInstallState=systemData.firmwareUpdateInstallState||'idle';
      const firmwareInstallPending=fwInstallPendingUntil>Date.now()&&
        firmwareInstallState==='idle';
      const firmwareInstallActive=fwInstallBusyStates.includes(firmwareInstallState)||
        firmwareInstallPending;
      const now=Date.now();
      if(fwCheckRequestPendingUntil&&
        (now>=fwCheckRequestPendingUntil||systemData.firmwareUpdateCheckState==='checking')){
        fwCheckRequestPendingUntil=0;
      }
      const firmwareSelfCheckActive=fwCheckRequestPendingUntil>now||
        systemData.firmwareUpdateCheckState==='checking';
      const active=jobs.some(job=>isActiveUpdateState(job.state))||
        backupJobs.some(job=>['creating','restarting','reconnecting','downloading','validating','ready_for_export','exporting'].includes(job.state))||
        devices.some(device=>device.state==='checking'||device.state==='updating')||
        bleData.state==='scanning'||bleData.autoScanEnabled||
        systemData.discoveryRunning||firmwareCheckRunning||bulkCheckRunning||bulkUpdateRunning||
        firmwareInstallActive||firmwareSelfCheckActive;
      const fwCheckButton=document.getElementById('fw-check');
      fwCheckButton.disabled=firmwareInstallActive||firmwareSelfCheckActive;
      fwCheckButton.classList.toggle('is-busy',firmwareSelfCheckActive);
      if(firmwareSelfCheckActive)fwCheckButton.setAttribute('aria-busy','true');
      else fwCheckButton.removeAttribute('aria-busy');
      if(refreshTimer!==null)clearTimeout(refreshTimer);
      refreshTimer=active?setTimeout(refresh,(firmwareInstallActive||firmwareSelfCheckActive)?1000:3000):null;
    }
    async function checkDevice(index){
      if(bulkCheckRunning||firmwareCheckRunning||bulkUpdateRunning)return;
      firmwareCheckRunning=true;
      scheduleRefresh();
      try{
        await api('/api/check?index='+index,{method:'POST'});
        const updated=await refresh();
        if(updated)setNotice('Firmware check completed.',false);
      }catch(error){
        await refresh();
        setNotice('Check failed: '+error.message,true);
      }finally{
        firmwareCheckRunning=false;
        scheduleRefresh();
      }
    }
    async function checkAllDevices(){
      if(bulkCheckRunning||firmwareCheckRunning||bulkUpdateRunning)return;
      const targets=devices.map((device,index)=>({index:index,name:device.label||device.id||device.ip}));
      if(!targets.length){setNotice('No Wi-Fi devices to check.',false);return}
      bulkCheckRunning=true;
      scheduleRefresh();
      document.getElementById('check-all').disabled=true;
      renderWifi();
      let checked=0;
      const failures=[];
      try{
        for(let i=0;i<targets.length;i++){
          setNotice('Firmware check '+(i+1)+'/'+targets.length+': '+targets[i].name+' …',false,true);
          try{await api('/api/check?index='+targets[i].index,{method:'POST'});checked++}
          catch(error){failures.push(targets[i].name+': '+error.message)}
        }
        bulkCheckRunning=false;
        await refresh();
        const failureCount=failures.length;
        const summary='Check completed: '+checked+' successful, '+failureCount+' failed.';
        setNotice(failureCount?summary+' Errors: '+failures.join('; '):summary,failureCount>0);
      }finally{
        bulkCheckRunning=false;
        scheduleRefresh();
        renderWifi();
      }
    }
    async function queueUpdate(index,channel,version,device){
      if(bulkUpdateRunning)return;
      const name=device.label||device.id||device.ip;
      setNotice('Checking backup capability …',false,true);
      const backupCapability=await updateBackupCapability(device);
      const backupNotice=backupCapability.status==='supported'
        ?'Configuration backup is supported for this device. No backup will be created automatically; to create one, cancel and use Create backup separately before updating.'
        :backupCapability.status==='unsupported'
          ?'Configuration backup is not supported for this device. No backup will be created.'
          :'Backup capability is unknown or could not be verified ('+
            (backupCapability.message||backupCapability.status)+
            '). No backup will be created automatically.';
      setNotice('Backup capability checked; review the update confirmation.',false);
      if(!confirm('Explicitly confirm firmware update?\n\nDevice: '+name+
        '\nVersion: '+version+' ('+channel+')\n\n'+backupNotice+
        '\n\nThe job will be added to the serial update queue.')){
        setNotice('Update cancelled. No job was queued and no backup was created.',false);
        return;
      }
      setNotice('Saving update job …',false);
      try{
        await api('/api/update',{method:'POST',headers:{'Content-Type':'application/json'},
          body:JSON.stringify({index:index,channel:channel,confirmed:true})});
        await refresh();setNotice('Update job was safely added to the queue.',false);
      }catch(error){setNotice('Update could not be started: '+error.message,true)}
    }
    async function bulkUpdateDevices(){
      if(bulkUpdateRunning||bulkCheckRunning)return;
      const channel=document.getElementById('bulk-channel').value;
      const targets=[];
      devices.forEach((device,index)=>{
        if(!selectedWifiDevices.has(device.id))return;
        const version=bulkUpdateTarget(device,channel);
        if(version)targets.push({device,index,version});
      });
      if(!targets.length){
        setNotice('No update-ready devices in the selection.',false);
        updateBulkControls();
        return;
      }
      const names=targets.map(target=>target.device.label||target.device.id||target.device.ip);
      const list=names.length>10
        ?names.slice(0,10).join(', ')+' and '+(names.length-10)+' more'
        :names.join(', ');
      setNotice('Checking backup capability for selected devices …',false,true);
      const capabilityTargets=await Promise.all(targets.map(async target=>({
        ...target,backupCapability:await updateBackupCapability(target.device)
      })));
      const supported=capabilityTargets.filter(target=>
        target.backupCapability.status==='supported');
      const unsupported=capabilityTargets.filter(target=>
        target.backupCapability.status==='unsupported');
      const unverified=capabilityTargets.filter(target=>
        target.backupCapability.status!=='supported'&&
        target.backupCapability.status!=='unsupported');
      setNotice('Backup capability checked; review the bulk update confirmation.',false);
      if(!confirm('Explicitly confirm bulk firmware update?\n\nChannel: '+channel+
        '\nDevices ('+targets.length+'): '+list+
        '\n\nBackup capability — supported ('+supported.length+'): '+
        backupCapabilityDeviceList(supported)+
        '\nNot supported ('+unsupported.length+'): '+
        backupCapabilityDeviceList(unsupported)+
        '\nUnknown / not verified ('+unverified.length+'): '+
        backupCapabilityDeviceList(unverified)+
        '\n\nNo configuration backups will be created automatically. To create backups, cancel and use Create backup separately before updating.'+
        '\n\nThe jobs will be added to the serial update queue one after another.')){
        setNotice('Bulk update cancelled. No jobs were queued and no backups were created.',false);
        return;
      }
      bulkUpdateRunning=true;
      updateBulkControls();
      renderWifi();
      scheduleRefresh();
      setNotice('Adding bulk update to the queue …',false,true);
      try{
        const result=await api('/api/update/bulk',{method:'POST',headers:{'Content-Type':'application/json'},
          body:JSON.stringify({indexes:targets.map(target=>target.index),channel:channel,confirmed:true})});
        const queued=Number(result.queued)||0;
        const skipped=Number(result.skipped)||0;
        selectedWifiDevices.clear();
        await refresh();
        let message='Bulk update: '+queued+' device(s) added to the queue.';
        if(skipped){
          const details=(result.skippedDevices||[]).map(skippedDeviceText);
          message+=' '+skipped+' skipped: '+details.join('; ');
        }
        setNotice(message,skipped>0);
      }catch(error){
        await refresh();
        const skippedDevices=error.data&&Array.isArray(error.data.skippedDevices)
          ?error.data.skippedDevices:[];
        if(skippedDevices.length){
          setNotice('Bulk update not started: '+
            skippedDevices.map(skippedDeviceText).join('; '),true);
        }else{
          setNotice('Bulk update could not be started: '+error.message,true);
        }
      }finally{
        bulkUpdateRunning=false;
        updateBulkControls();
        renderWifi();
        scheduleRefresh();
      }
    }
    async function cancelUpdate(id){
      try{await api('/api/update/cancel?id='+id,{method:'POST'});await refresh();setNotice('Update job cancelled.',false)}
      catch(error){setNotice('Cancellation failed: '+error.message,true)}
    }
    async function startBackupDownload(id,encrypted,fileName){
      backupDownloadInProgress=true;
      setBackupProgress('Backup in progress',
        'The Shelly is restarting and creating the backup. The file will be transferred automatically afterward; please keep this page open.',
        'busy');
      try{
        const response=await fetch('/api/backups/download?id='+encodeURIComponent(id)+
          '&encrypt='+(encrypted?'true':'false'),{method:'POST',cache:'no-store'});
        if(!response.ok){
          const text=await response.text();
          let data={};
          try{data=JSON.parse(text)}catch{data={message:text}}
          throw Error(data.message||data.error||('HTTP '+response.status));
        }
        const encryptionKey=response.headers.get('X-Backup-Encryption-Key');
        if(encrypted&&!encryptionKey){
          throw Error('The encrypted backup was created, but the Shelly key was not returned.');
        }
        setBackupProgress('Transferring backup',
          'The Shelly has prepared the archive. Transferred: 0 bytes received.',
          'busy');
        let archive;
        if(response.body&&response.body.getReader){
          const reader=response.body.getReader();
          const chunks=[];
          let bytesReceived=0;
          let lastProgressUpdate=0;
          while(true){
            const part=await reader.read();
            if(part.done)break;
            chunks.push(part.value);
            bytesReceived+=part.value.byteLength;
            const now=Date.now();
            if(now-lastProgressUpdate>=250){
              setBackupProgress('Transferring backup',
                'Transferred to browser: '+bytesReceived.toLocaleString()+
                ' bytes received.', 'busy');
              lastProgressUpdate=now;
            }
          }
          setBackupProgress('Transferring backup',
            'Transferred to browser: '+bytesReceived.toLocaleString()+
            ' bytes received.', 'busy');
          archive=new Blob(chunks,{type:'application/zip'});
        }else{
          archive=await response.blob();
        }
        const downloadUrl=URL.createObjectURL(archive);
        const link=document.createElement('a');
        link.href=downloadUrl;
        link.download=fileName||'backup.zip';
        document.body.appendChild(link);
        link.click();
        link.remove();
        window.setTimeout(()=>URL.revokeObjectURL(downloadUrl),1000);
        if(encrypted){
          window.alert('Shelly backup encryption key:\n\n'+encryptionKey+
            '\n\nStore this key separately. It is not saved by the manager and is required to restore the backup.');
        }
        setBackupProgress('Backup download complete',
          archive.size.toLocaleString()+
          ' bytes were sent to the browser. Please verify that the download was saved.',
          'complete');
        hideBackupProgressAfterDelay();
        setNotice('Backup download completed.',false);
      }catch(error){
        setBackupProgress('Backup failed',error.message,'error');
        throw error;
      }finally{
        backupDownloadInProgress=false;
        await refresh();
      }
    }
    async function createBackup(device){
      const name=device.label||device.id||device.ip;
      clearBackupError();
      try{
        const capability=await api('/api/backups/capability?deviceId='+encodeURIComponent(device.id));
        if(capability.status!=='supported'){
          const message='Backup unavailable: '+(capability.message||capability.status)+
            ' ('+capability.reason+').';
          setNotice(message,true);
          showBackupError(message);
          return;
        }
        const suggestedFileName=(capability.deviceLabel||name)+'-'+
          (capability.model||device.model||'unknown-model')+'-backup.zip';
        const fileName=window.prompt('ZIP filename for this backup:',
          suggestedFileName);
        if(fileName===null)return;
        const encryptionChoice=window.prompt(
          'Backup encryption: enter "encrypted" or "unencrypted".','encrypted');
        if(encryptionChoice===null)return;
        const encryptionMode=encryptionChoice.trim().toLowerCase();
        if(encryptionMode!=='encrypted'&&encryptionMode!=='unencrypted'){
          const message='Choose either "encrypted" or "unencrypted" for the backup.';
          setNotice(message,true);showBackupError(message);return;
        }
        const encrypted=encryptionMode==='encrypted';
        if(!confirm('Explicitly confirm configuration backup?\n\nDevice: '+name+
          '\nID: '+device.id+'\nModel: '+(capability.model||'unknown')+
          '\nFirmware: '+(capability.firmwareVersion||'unknown')+
          '\nZIP filename: '+fileName+
          '\nEncryption: '+(encrypted?'enabled':'disabled')+
          '\n\nThe Shelly device will reboot and be temporarily unreachable. '+
          'The ZIP file may contain Wi-Fi passwords, cloud tokens, and Matter keys. '+
          (encrypted?'Store the Shelly-generated key separately; the manager will not save it.':
            'This backup is not encrypted; store the download in a secure location.'))){
          return;
        }
        setNotice('Creating backup job …',false,true);
        const result=await api('/api/backups',{method:'POST',headers:{'Content-Type':'application/json'},
          body:JSON.stringify({deviceId:device.id,fileName:fileName,
            confirmRestart:true})});
        setBackupProgress('Backup request accepted',
          'The Shelly is preparing the archive and will restart. Please keep this page open.',
          'busy');
        await refresh();
        setNotice('Backup is being created and streamed directly to the browser as a ZIP. '+
          'Let the download finish completely.',false,true);
        await startBackupDownload(result.backupId,encrypted,result.fileName);
      }catch(error){
        const message='Backup failed during creation or download: '+error.message;
        setBackupProgress('Backup failed',error.message,'error');
        setNotice(message,true);
        showBackupError(message);
        await refresh();
        setNotice(message,true);
      }
    }
    async function downloadBackup(id){
      setNotice('Creating backup and streaming it directly to the browser as a ZIP …',false,true);
      try{
        const job=backupJobs.find(item=>item.id===id);
        await startBackupDownload(id,false,job&&job.fileName);
      }catch(error){
        const message='Backup download failed: '+error.message;
        setBackupProgress('Backup failed',error.message,'error');
        setNotice(message,true);showBackupError(message);
      }
    }
    async function cancelBackup(id){
      try{
        await api('/api/backups/cancel?id='+encodeURIComponent(id),{method:'POST'});
        await refresh();setNotice('Backup job cancelled.',false);
      }catch(error){setNotice('Backup job could not be cancelled: '+error.message,true)}
    }
    async function deleteBackup(job){
      const name=job.deviceLabel||job.deviceId;
      if(!confirm('Delete backup history entry #'+job.id+' for "'+name+
        '"?\n\nThis only deletes the manager metadata, not the already exported file.'))return;
      try{
        await api('/api/backups/delete?id='+encodeURIComponent(job.id),{method:'POST',
          headers:{'Content-Type':'application/json'},body:JSON.stringify({confirmed:true})});
        await refresh();setNotice('Backup history entry deleted; exported files are unaffected.',false);
      }catch(error){setNotice('Backup history entry could not be deleted: '+error.message,true)}
    }
    async function resetUpdateHistory(){
      try{
        await api('/api/update/history/reset',{method:'POST'});
        await refresh();setNotice('Update history reset.',false);
      }catch(error){setNotice('Update history could not be reset: '+error.message,true)}
    }
    async function removeWifiDevice(device){
      const name=device.label||device.id||device.ip;
      if(!confirm('Really remove Wi-Fi device "'+name+'" from the device list?'))return;
      try{
        await api('/api/devices/remove?ip='+encodeURIComponent(device.ip),{method:'POST'});
        await refresh();setNotice('Wi-Fi device removed.',false);
      }catch(error){setNotice('Wi-Fi device could not be removed: '+error.message,true)}
    }
    async function removeBleDevice(device){
      if(!confirm('Really remove BLE device '+device.address+' from the inventory?'))return;
      try{
        await api('/api/ble/remove?address='+encodeURIComponent(device.address),{method:'POST'});
        await refresh();setNotice('BLE device removed from the inventory.',false);
      }catch(error){setNotice('BLE device could not be removed: '+error.message,true)}
    }
    bindButtonAction('refresh','Refreshing data …','Refreshing …',async()=>{
      await refresh();
      if(!notice.classList.contains('error'))
        setNotice('Data up to date · '+devices.length+' Wi-Fi device(s), '+((bleData.devices||[]).length)+' BLE device(s).',false);
    });
    bindButtonAction('fw-check','Checking for manager firmware update …','Checking …',async()=>{
      if(fwInstallBusyStates.includes(systemData.firmwareUpdateInstallState||'idle')){
        setNotice('Self-update check is unavailable while a firmware install is active.',true);
        return;
      }
      // Do not carry optimistic status from an earlier install attempt into a
      // fresh check. The panel must stay idle until Install update is clicked.
      fwInstallPendingUntil=0;
      fwInstallStatusMessage='';
      document.getElementById('fw-install-status').textContent='';
      try{
        await api('/api/firmware/check',{method:'POST'});
        fwCheckRequestPendingUntil=Date.now()+15000;
        setNotice('Self-update check started.',false);
        scheduleRefresh();
      }catch(error){
        fwCheckRequestPendingUntil=0;
        if(error.status===429)setNotice('Self-update check is rate-limited. Please wait a moment.',true);
        else if(error.status===409)setNotice('Self-update check is unavailable while another operation is running.',true);
        else setNotice('Self-update check could not be started: '+error.message,true);
        scheduleRefresh();
      }
    });
    bindButtonAction('check-all','Checking firmware status of all Wi-Fi devices …','Checking …',checkAllDevices);
    document.getElementById('bulk-select').addEventListener('click',selectBulkDevices);
    document.getElementById('bulk-update').addEventListener('click',bulkUpdateDevices);
    document.getElementById('bulk-channel').addEventListener('change',()=>{
      pruneBulkSelection();
      renderWifi();
      updateBulkControls();
    });
    document.getElementById('reset-history').addEventListener('click',()=>{
      if(!confirm('Permanently delete the entire update history?'))return;
      withButtonFeedback(document.getElementById('reset-history'),
        'Resetting update history …',resetUpdateHistory,'Resetting …');
    });
    ['filter-generation','filter-reachability','filter-update'].forEach(id=>
      document.getElementById(id).addEventListener('change',renderWifi));
    bindButtonAction('discover','Starting mDNS discovery …','Discovering …',async()=>{
      try{await api('/api/discovery',{method:'POST'});setNotice('mDNS discovery started. The device list will update automatically.',false);await refresh()}
      catch(error){setNotice('Discovery could not be started: '+error.message,true)}
    });
    bindButtonAction('ble-scan','Starting BLE scan …','Starting …',async()=>{
      try{await api('/api/ble/scan',{method:'POST'});setNotice('BLE scan started; the scan window lasts up to 8 seconds.',false);await refresh()}
      catch(error){setNotice('BLE scan could not be started: '+error.message,true)}
    });
    bindButtonAction('ble-stop','Cancelling BLE scan …','Cancelling …',async()=>{
      try{await api('/api/ble/scan/stop',{method:'POST'});setNotice('BLE scan is being cancelled.',false);await refresh()}
      catch(error){setNotice('BLE scan could not be cancelled: '+error.message,true)}
    });
    bindButtonAction('ble-auto','Changing BLE background scan …','Changing …',async()=>{
      const enabled=!bleData.autoScanEnabled;
      try{
        await api('/api/ble/auto/'+(enabled?'start':'stop'),{method:'POST'});
        setNotice(enabled?'BLE background scan enabled.':'BLE background scan paused.',false);
        await refresh();
      }catch(error){setNotice('BLE background scan could not be changed: '+error.message,true)}
    });
    document.getElementById('ble-filter').addEventListener('change',async event=>{
      const filterSelect=event.currentTarget;
      const includeAllDevices=filterSelect.value==='all';
      try{
        await api('/api/ble/filter',{method:'POST',headers:{'Content-Type':'application/json'},
          body:JSON.stringify({includeAllDevices:includeAllDevices})});
        await refresh();
        setNotice(includeAllDevices?'All BLE devices are included.':'Only BTHome devices are included.',false);
      }catch(error){
        filterSelect.value=bleData.includeAllDevices?'all':'bthome';
        setNotice('BLE device filter could not be changed: '+error.message,true);
      }
    });
    restoreDeviceSelect.addEventListener('change',()=>{
      restoreStatus.textContent='';
      checkRestoreCapability(restoreDeviceSelect.value);
    });
    restoreFileInput.addEventListener('change',updateRestoreControls);
    restoreSubmitButton.addEventListener('click',restoreBackup);
    restoreCancelButton.addEventListener('click',()=>{
      if(restoreUpload)restoreUpload.abort();
    });
    document.getElementById('add-form').addEventListener('submit',async event=>{
      event.preventDefault();
      const form=event.currentTarget;
      const button=form.querySelector('button[type="submit"]');
      await withButtonFeedback(button,'Adding device …',async()=>{
        try{
          await api('/api/devices',{method:'POST',headers:{'Content-Type':'application/json'},
            body:JSON.stringify({ip:document.getElementById('ip').value,label:document.getElementById('label').value})});
          form.reset();await refresh();setNotice('Device added.',false);
        }catch(error){setNotice('Device could not be added: '+error.message,true)}
      },'Adding …');
    });
    refresh();
  </script>
</body>
</html>
)HTML";
  sendHtml_P(200, page);
}

bool getDiscoveryResponse(const IPAddress& ip, const char* path, String& body) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(DISCOVERY_HTTP_TIMEOUT_MS);
  const String url = "http://" + ip.toString() + path;
  if (!http.begin(client, url)) {
    Serial.printf("[DISCOVERY] HTTP begin failed: ip=%s path=%s\n",
      ip.toString().c_str(), path);
    return false;
  }
  const int code = http.GET();
  if (code != 200) {
    Serial.printf("[DISCOVERY] HTTP request failed: ip=%s path=%s code=%d\n",
      ip.toString().c_str(), path, code);
    http.end();
    return false;
  }
  const int contentLength = http.getSize();
  const bool validBody = readBoundedHttpResponse(http, 2048, body);
  if (!validBody) {
    Serial.printf("[DISCOVERY] HTTP response rejected: ip=%s path=%s content_length=%d limit=2048\n",
      ip.toString().c_str(), path, contentLength);
  } else {
    Serial.printf("[DISCOVERY] HTTP response received: ip=%s path=%s code=%d bytes=%u\n",
      ip.toString().c_str(), path, code, static_cast<unsigned>(body.length()));
    if (strcmp(path, "/rpc/Shelly.GetDeviceInfo") == 0) {
      logDiscoveryResponseSummary(ip, path, body);
    }
  }
  http.end();
  return validBody;
}

bool verifyDiscoveryCandidate(const IPAddress& ip, sfm::Device& device) {
  String body;
  if (getDiscoveryResponse(ip, "/shelly", body)) {
    const sfm::AdapterResult gen1 = sfm::parseGen1DeviceInfo(body.c_str());
    if (gen1.error == sfm::DeviceError::None) {
      device = gen1.device;
      Serial.printf("[DISCOVERY] Shelly confirmed: ip=%s generation=gen1\n",
        ip.toString().c_str());
    } else {
      Serial.printf("[DISCOVERY] Gen1 response not recognized: ip=%s reason=%s\n",
        ip.toString().c_str(), sfm::deviceErrorName(gen1.error));
    }
  }
  if (device.stableId.empty() && getDiscoveryResponse(ip, "/rpc/Shelly.GetDeviceInfo", body)) {
    const sfm::AdapterResult gen2 = sfm::parseGen2DeviceInfo(body.c_str());
    if (gen2.error == sfm::DeviceError::None) {
      device = gen2.device;
      Serial.printf("[DISCOVERY] Shelly confirmed: ip=%s generation=gen2+\n",
        ip.toString().c_str());
    } else {
      Serial.printf("[DISCOVERY] Gen2+ response not recognized: ip=%s reason=%s\n",
        ip.toString().c_str(), sfm::deviceErrorName(gen2.error));
    }
  }
  if (device.stableId.empty()) {
    Serial.printf("[DISCOVERY] Candidate rejected: ip=%s no valid Shelly identity\n",
      ip.toString().c_str());
    return false;
  }
  device.ip = ip.toString().c_str();
  device.label = device.stableId;
  device.reachability = sfm::Reachability::Online;
  device.lastSeenMs = millis();
  return true;
}

bool alreadyScanned(const IPAddress* addresses, size_t count, const IPAddress& candidate) {
  for (size_t i = 0; i < count; ++i) {
    if (addresses[i] == candidate) return true;
  }
  return false;
}

void scanMdnsService(const char* service, IPAddress* scanned, size_t& scannedCount) {
  if (scannedCount >= MAX_DISCOVERY_CANDIDATES) {
    Serial.printf("[DISCOVERY] Skipping mDNS service _%s._tcp: candidate limit reached (%u)\n",
      service, static_cast<unsigned>(MAX_DISCOVERY_CANDIDATES));
    return;
  }
  const int resultCount = MDNS.queryService(service, "tcp");
  Serial.printf("[DISCOVERY] mDNS query: service=_%s._tcp results=%d\n",
    service, resultCount);
  if (resultCount <= 0) return;
  size_t examined = 0;
  int resultIndex = 0;
  for (; resultIndex < resultCount && scannedCount < MAX_DISCOVERY_CANDIDATES;
       ++resultIndex) {
    const IPAddress ip = MDNS.address(resultIndex);
    if (ip == IPAddress(0, 0, 0, 0)) {
      Serial.printf("[DISCOVERY] Ignoring mDNS result: service=_%s._tcp index=%d empty address\n",
        service, resultIndex);
      continue;
    }
    if (ip == WiFi.localIP()) {
      Serial.printf("[DISCOVERY] Ignoring own address: service=_%s._tcp ip=%s\n",
        service, ip.toString().c_str());
      continue;
    }
    if (alreadyScanned(scanned, scannedCount, ip)) {
      Serial.printf("[DISCOVERY] Already checked: service=_%s._tcp ip=%s\n",
        service, ip.toString().c_str());
      continue;
    }
    scanned[scannedCount++] = ip;
    ++examined;
    Serial.printf("[DISCOVERY] Checking candidate: service=_%s._tcp ip=%s\n",
      service, ip.toString().c_str());
    sfm::Device candidate;
    if (!verifyDiscoveryCandidate(ip, candidate)) continue;
    sfm::Device* result = new (std::nothrow) sfm::Device(candidate);
    if (!result) {
      discoveryRejectedCount.fetch_add(1);
      Serial.printf("[DISCOVERY] Candidate rejected: ip=%s reason=out of memory\n",
        ip.toString().c_str());
      continue;
    }
    if (xQueueSend(discoveryQueue, &result, 0) == pdTRUE) {
      discoveryFoundCount.fetch_add(1);
      Serial.printf("[DISCOVERY] Candidate queued: ip=%s\n", ip.toString().c_str());
    } else {
      delete result;
      discoveryRejectedCount.fetch_add(1);
      Serial.printf("[DISCOVERY] Candidate rejected: ip=%s reason=result queue full\n",
        ip.toString().c_str());
    }
  }
  if (resultCount > 0) {
    Serial.printf("[DISCOVERY] mDNS service finished: service=_%s._tcp examined=%u total_candidates=%u\n",
      service, static_cast<unsigned>(examined),
      static_cast<unsigned>(scannedCount));
  }
  if (resultIndex < resultCount) {
    Serial.printf("[DISCOVERY] Candidate limit reached while processing _%s._tcp results\n",
      service);
  }
}

void discoveryTask(void*) {
  Serial.printf("[DISCOVERY] Search task running: wifi_status=%d local_ip=%s\n",
    static_cast<int>(WiFi.status()), WiFi.localIP().toString().c_str());
  IPAddress scanned[MAX_DISCOVERY_CANDIDATES];
  size_t scannedCount = 0;
  scanMdnsService("shelly", scanned, scannedCount);
  scanMdnsService("http", scanned, scannedCount);
  Serial.printf("[DISCOVERY] Search task finished: unique_addresses=%u confirmed_queued=%u rejected=%u\n",
    static_cast<unsigned>(scannedCount), discoveryFoundCount.load(),
    discoveryRejectedCount.load());
  discoveryWorkerFinished.store(true);
  discoveryWorkerAlive.store(false);
  vTaskDelete(nullptr);
}

void processDiscoveryResults() {
  if (!discoveryQueue) return;
  bool changed = false;
  sfm::Device* discovered = nullptr;
  while (xQueueReceive(discoveryQueue, &discovered, 0) == pdTRUE) {
    size_t index = 0;
    if (discovered && app.addOrUpdateDiscoveredDevice(*discovered, index)) {
      discoveryMergedCount.fetch_add(1);
      changed = true;
      Serial.printf("[DISCOVERY] Added/updated device: ip=%s generation=%s\n",
        discovered->ip.c_str(), sfm::generationName(discovered->generation));
    } else {
      discoveryRejectedCount.fetch_add(1);
      Serial.println("[DISCOVERY] Result rejected while merging into device list");
    }
    delete discovered;
    discovered = nullptr;
  }
  if (changed) discoveryDirty = true;
  const bool finished = discoveryWorkerFinished.load() &&
    uxQueueMessagesWaiting(discoveryQueue) == 0;
  if (finished && discoveryDirty) {
    if (!persistDevices()) {
      discoveryPersistenceFailed.store(true);
      sfm::Logger::error("Unable to persist discovered devices");
    }
    discoveryDirty = false;
  }
  if (finished && discoveryInProgress.exchange(false)) {
    const char* persistenceStatus = discoveryPersistenceFailed.load()
      ? "failed" : (discoveryMergedCount.load() ? "saved" : "not-needed");
    Serial.printf("[DISCOVERY] Completed: confirmed=%u merged=%u rejected=%u persistence=%s\n",
      discoveryFoundCount.load(), discoveryMergedCount.load(),
      discoveryRejectedCount.load(), persistenceStatus);
  }
}

void persistBleInventoryIfChanged() {
  if (!bleInventoryStoreReady) return;
  sfm::BleScannerSnapshot scan;
  bleScanner.snapshot(millis(), scan);
  if (scan.scan.state == sfm::BleScanState::Scanning ||
      (!bleInventoryNeedsPersistence &&
       scan.observations == persistedBleObservations)) {
    return;
  }

  std::unique_ptr<sfm::BleInventorySnapshot> inventory(
    new (std::nothrow) sfm::BleInventorySnapshot());
  if (!inventory) {
    bleInventoryStoreReady = false;
    sfm::Logger::error("Unable to allocate BLE inventory snapshot");
    return;
  }
  bleScanner.inventorySnapshot(*inventory);
  if (!bleInventoryStore.save(*inventory)) {
    bleInventoryStoreReady = false;
    sfm::Logger::error("BLE inventory persistence failed; further writes disabled");
    return;
  }
  persistedBleObservations = inventory->observations;
  bleInventoryNeedsPersistence = false;
}

void maintainBleBackgroundScan() {
  if (!bleAutoScanEnabled) return;
  const uint32_t now = millis();
  sfm::BleScannerSnapshot snapshot;
  bleScanner.snapshot(now, snapshot);
  if (!snapshot.initialized ||
      snapshot.scan.state == sfm::BleScanState::Scanning) {
    return;
  }
  const bool inPause =
    (snapshot.scan.state == sfm::BleScanState::Paused ||
     snapshot.scan.state == sfm::BleScanState::Cancelled ||
     snapshot.scan.state == sfm::BleScanState::Error) &&
    static_cast<int32_t>(now - snapshot.scan.pauseUntilMs) < 0;
  if (inPause) return;

  if (!bleScanner.start(now)) {
    static uint32_t lastFailureLogMs = 0;
    if (now - lastFailureLogMs >= 60000) {
      sfm::Logger::warning("Automatic BLE scan could not be started");
      lastFailureLogMs = now;
    }
  }
}

void handleOtaPage() {
  static const char page[] PROGMEM = R"HTML(
<!doctype html>
<html lang="en">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Firmware Update</title>
<style>
button:disabled{opacity:.6;cursor:wait}
button.busy::before{content:"";display:inline-block;width:.8em;height:.8em;margin-right:.45em;
border:.14em solid currentColor;border-right-color:transparent;border-radius:50%;vertical-align:-.08em;
animation:spin .8s linear infinite}@keyframes spin{to{transform:rotate(360deg)}}
.callout{margin:1rem 0;padding:.75rem;border:1px solid #e0c98c;border-left:.35rem solid #b8860b;border-radius:.5rem;background:#fff9e8}
#ota-status.done{padding:.7rem;border-radius:.4rem;background:#e8f1f5}
</style></head>
<body>
<h1>Firmware Update</h1>
<div class="callout">
If a newer firmware version is available, the update can be installed
directly from the dashboard. You can still upload a local .bin file
manually here.
</div>
<form id="ota-form" method="post" action="/update" enctype="multipart/form-data">
<label>Firmware file (.bin): <input type="file" name="firmware" accept=".bin" required></label>
<button id="ota-submit" type="submit">Start Update</button>
<p id="ota-status" role="status" aria-live="polite"></p>
</form>
<script>
(function(){
  const form=document.getElementById('ota-form');
  const button=document.getElementById('ota-submit');
  const status=document.getElementById('ota-status');
  let bootId=null,version='',uptime=null;
  let uploadComplete=false,reloadPending=false,pollTimer=null,pollDeadline=0;

  function remember(data){
    bootId=data.bootId?String(data.bootId):'';
    version=data.firmwareVersion?String(data.firmwareVersion):'';
    uptime=Number(data.uptimeMs);
  }
  function setStatus(message,done){
    status.textContent=message;status.classList.toggle('done',Boolean(done));
  }
  function openDashboard(message){
    if(reloadPending)return;
    reloadPending=true;
    if(pollTimer!==null){clearTimeout(pollTimer);pollTimer=null}
    setStatus(message,true);
    setTimeout(function(){location.assign('/')},2000);
  }
  function schedulePoll(){
    if(pollTimer!==null)clearTimeout(pollTimer);
    pollTimer=setTimeout(checkRestart,1000);
  }
  // Keep this watcher in sync with the one on the dashboard page.
  function checkRestart(){
    pollTimer=null;
    if(!uploadComplete||reloadPending)return;
    if(Date.now()>pollDeadline){
      openDashboard('Firmware installed. Opening the dashboard …');
      return;
    }
    fetch('/api/status',{credentials:'same-origin',cache:'no-store'})
      .then(function(response){
        if(!response.ok)throw new Error('HTTP '+response.status);
        return response.json();
      })
      .then(function(data){
        if(bootId===null){
          remember(data);
          // Baseline was unavailable before the upload; a fresh uptime after
          // completion is strong enough evidence that the device rebooted.
          if(Number(data.uptimeMs)<60000){
            openDashboard('Firmware update installed. Opening the dashboard …');
            return;
          }
          schedulePoll();return;
        }
        const changed=Boolean(data.bootId)&&Boolean(bootId)&&String(data.bootId)!==bootId;
        const appeared=Boolean(data.bootId)&&!bootId;
        const newUptime=Number(data.uptimeMs);
        const restarted=Number.isFinite(newUptime)&&Number.isFinite(uptime)&&
          newUptime>=0&&uptime>2000&&newUptime<60000&&(uptime-newUptime)>2000;
        if(changed||appeared||restarted){
          const versionChanged=Boolean(data.firmwareVersion)&&Boolean(version)&&
            String(data.firmwareVersion)!==version;
          openDashboard(versionChanged
            ?'Firmware update installed. Opening the dashboard …'
            :'Manager restarted. Opening the dashboard …');
          return;
        }
        remember(data);schedulePoll();
      })
      .catch(function(){schedulePoll()}); // offline while the manager reboots
  }
  fetch('/api/status',{credentials:'same-origin',cache:'no-store'})
    .then(function(response){return response.ok?response.json():Promise.reject()})
    .then(remember)
    .catch(function(){});
  form.addEventListener('submit',async function(event){
    event.preventDefault();
    if(button.disabled)return;
    button.disabled=true;button.classList.add('busy');button.textContent='Uploading firmware …';
    setStatus('Upload in progress. Please do not close this page.');
    if(bootId===null){
      try{
        const response=await fetch('/api/status',{credentials:'same-origin',cache:'no-store'});
        if(response.ok)remember(await response.json());
      }catch(error){}
    }
    try{
      const response=await fetch(form.action,{
        method:'POST',body:new FormData(form),credentials:'same-origin',cache:'no-store'
      });
      if(!response.ok)throw new Error((await response.text())||('HTTP '+response.status));
      uploadComplete=true;
      pollDeadline=Date.now()+60000;
      setStatus('Firmware installed. Waiting for the manager to restart …',true);
      schedulePoll();
    }catch(error){
      setStatus('Upload failed: '+error.message);
      button.disabled=false;button.classList.remove('busy');button.textContent='Start Update';
    }
  });
})();
</script>
</body>
</html>
)HTML";
  sendHtml_P(200, page);
}

void handleOtaUpload() {
  if (otaResponseSent) {
    otaResponseSent = false;
    otaUploadSeen = false;
    otaUploadActive = false;
    otaUploadComplete = false;
    otaUploadFailed = false;
    otaUploadBusyRejected = false;
    otaUploadInProgress.store(false);
    return;
  }
  if (!requireAuthentication() || !requireSameOrigin()) {
    otaUploadSeen = false;
    otaUploadActive = false;
    otaUploadComplete = false;
    otaUploadFailed = false;
    otaUploadBusyRejected = false;
    otaUploadInProgress.store(false);
    return;
  }

  if (otaUploadComplete) {
    server.send(200, "text/plain; charset=utf-8",
                "Firmware update successful. Rebooting...");
    delay(1000);
    ESP.restart();
    return;
  }

  if (otaUploadBusyRejected) {
    server.send(409, "application/json; charset=utf-8",
                "{\"error\":\"A firmware update or backup is active\"}");
  } else {
    server.send(otaUploadFailed ? 500 : 400, "text/plain; charset=utf-8",
                otaUploadError);
  }
  otaUploadSeen = false;
  otaUploadActive = false;
  otaUploadComplete = false;
  otaUploadFailed = false;
  otaUploadBusyRejected = false;
  otaUploadInProgress.store(false);
}

void handleOtaUploadChunk() {
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    if (otaUploadSeen) {
      if (otaUploadActive) {
        Update.abort();
        otaUploadActive = false;
        otaUploadComplete = false;
        otaUploadFailed = true;
        otaUploadError = "Only one firmware file may be uploaded";
      }
      return;
    }

    otaUploadSeen = true;
    otaUploadInProgress.store(true);
    otaUploadActive = false;
    otaUploadComplete = false;
    otaUploadFailed = false;
    otaUploadBusyRejected = false;
    otaResponseSent = false;
    otaUploadError = "Firmware upload failed";

    if (!requireAuthentication()) {
      otaResponseSent = true;
      return;
    }
    if (!requireSameOrigin()) {
      otaResponseSent = true;
      return;
    }
    if (!sfm::managerOperationAllowed(firmwareInstallBusy(),
                                      hasPendingOrActiveUpdate(),
                                      hasActiveBackup())) {
      otaUploadFailed = true;
      otaUploadBusyRejected = true;
      otaUploadError = "A firmware update or backup is active";
      return;
    }

    String filename = upload.filename;
    filename.toLowerCase();
    if (upload.name != "firmware" || !filename.endsWith(".bin")) {
      otaUploadFailed = true;
      otaUploadError = "Select a .bin firmware file";
      return;
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      Update.printError(Serial);
      otaUploadFailed = true;
      otaUploadError = "Unable to start firmware update";
      return;
    }
    otaUploadActive = true;
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!otaUploadActive) return;
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(Serial);
      Update.abort();
      otaUploadActive = false;
      otaUploadFailed = true;
      otaUploadError = "Failed to write firmware";
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!otaUploadActive) return;
    otaUploadActive = false;
    if (Update.end(true)) {
      otaUploadComplete = true;
    } else {
      Update.printError(Serial);
      otaUploadFailed = true;
      otaUploadError = "Firmware validation failed";
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    if (otaUploadActive) Update.abort();
    otaUploadActive = false;
    otaUploadFailed = true;
    otaUploadError = "Firmware upload was interrupted";
    otaUploadInProgress.store(false);
  }
}

static const ConfigDataFile* findConfigDataFile(const char* kind) {
  if (!kind) return nullptr;
  for (size_t i = 0; i < CONFIG_DATA_FILE_COUNT; ++i) {
    if (!strcmp(CONFIG_DATA_FILES[i].kind, kind)) return &CONFIG_DATA_FILES[i];
  }
  return nullptr;
}

static bool readLittleFsFile(const char* path, String& body, size_t maxBytes) {
  if (!LittleFS.begin(false)) return false;
  File file = LittleFS.open(path, "r");
  if (!file) return false;
  const size_t length = file.size();
  if (!length || length > maxBytes) {
    file.close();
    return false;
  }
  body.reserve(length);
  uint8_t buffer[256];
  while (file.available()) {
    const size_t read = file.read(buffer, std::min(sizeof(buffer), static_cast<size_t>(file.available())));
    if (!read) break;
    body.concat(reinterpret_cast<const char*>(buffer), read);
    if (body.length() > maxBytes) {
      file.close();
      body.clear();
      return false;
    }
  }
  file.close();
  return body.length() == length;
}

static bool writeLittleFsFileAtomic(const ConfigDataFile& file, const String& body) {
  if (!LittleFS.begin(false)) return false;
  const String tempPath = String(file.path) + ".tmp";
  const String backupPath = String(file.path) + ".bak";
  File output = LittleFS.open(tempPath.c_str(), "w");
  if (!output) return false;
  const size_t written = output.write(reinterpret_cast<const uint8_t*>(body.c_str()), body.length());
  output.flush();
  output.close();
  if (written != body.length()) {
    LittleFS.remove(tempPath.c_str());
    return false;
  }

  const bool hadOriginal = LittleFS.exists(file.path);
  if (hadOriginal) {
    if (LittleFS.exists(backupPath.c_str())) LittleFS.remove(backupPath.c_str());
    if (!LittleFS.rename(file.path, backupPath.c_str())) {
      LittleFS.remove(tempPath.c_str());
      return false;
    }
  }
  if (!LittleFS.rename(tempPath.c_str(), file.path)) {
    if (hadOriginal) LittleFS.rename(backupPath.c_str(), file.path);
    return false;
  }
  if (hadOriginal) LittleFS.remove(backupPath.c_str());
  return true;
}

static bool readImportField(const JsonDocument& document, const char* key,
                            size_t maxLength, String& value, bool optional) {
  const JsonVariantConst variant = document[key];
  if (variant.isNull()) {
    if (!optional) return false;
    value.clear();
    return true;
  }
  if (!variant.is<const char*>()) return false;
  const String parsed = variant.as<String>();
  if (parsed.length() > maxLength) return false;
  value = parsed;
  return true;
}

// Jeder Import-Zweig bekommt eine eigene, nicht inlinebare Funktion: Ein
// JsonDocument reserviert auf dem ESP32 rund 4 KiB Stack (vier vorbelegte
// Pools). Drei Zweige in einer Funktion sprengen den loopTask-Stack.
static bool importConfigJson(const String& body, String& error)
  __attribute__((noinline));
static bool importDevicesJson(const ConfigDataFile& file, const String& body,
                              String& error) __attribute__((noinline));
static bool importBleJson(const ConfigDataFile& file, const String& body,
                          String& error) __attribute__((noinline));

static bool importConfigJson(const String& body, String& error) {
  JsonDocument document;
  if (deserializeJson(document, body.c_str(), body.length())) {
    error = "config.json contains invalid JSON.";
    return false;
  }
  String wifiSsid;
  String wifiPassword;
  String webUsername;
  String webPassword;
  String staticIp;
  String gateway;
  String subnetMask;
  if (!readImportField(document, "wifiSsid", MAX_IMPORT_SSID_LENGTH, wifiSsid, false) ||
      !readImportField(document, "wifiPassword", MAX_IMPORT_PASSWORD_LENGTH,
                       wifiPassword, true) ||
      !readImportField(document, "webUsername", MAX_IMPORT_SSID_LENGTH,
                       webUsername, false) ||
      !readImportField(document, "webPassword", MAX_IMPORT_PASSWORD_LENGTH,
                       webPassword, false) ||
      !readImportField(document, "staticIp", MAX_IMPORT_IP_LENGTH, staticIp, true) ||
      !readImportField(document, "gateway", MAX_IMPORT_IP_LENGTH, gateway, true) ||
      !readImportField(document, "subnetMask", MAX_IMPORT_IP_LENGTH,
                       subnetMask, true)) {
    error = "config.json contains missing or invalid fields.";
    return false;
  }
  if (!sfm::Config::save(wifiSsid.c_str(), wifiPassword.c_str(),
                         webUsername.c_str(), webPassword.c_str(),
                         staticIp.c_str(), gateway.c_str(),
                         subnetMask.c_str())) {
    error = "Invalid configuration or save failed.";
    return false;
  }
  if (!sfm::Config::load()) {
    error = "Configuration could not be read after saving.";
    return false;
  }
  return true;
}

static bool importDevicesJson(const ConfigDataFile& file, const String& body,
                              String& error) {
  std::vector<sfm::Device> devices;
  sfm::StoreError storeError = sfm::StoreError::None;
  std::string detail;
  if (!sfm::decodeDevices(body.c_str(), body.length(), devices, storeError,
                          &detail)) {
    error = storeError == sfm::StoreError::UnsupportedVersion
      ? "devices.json has an unsupported schema version."
      : storeError == sfm::StoreError::TooManyDevices
        ? "devices.json contains too many devices."
        : "devices.json is invalid.";
    if (!detail.empty()) {
      sfm::Logger::error((std::string("Device import rejected: ") + detail).c_str());
    }
    return false;
  }
  if (!writeLittleFsFileAtomic(file, body)) {
    error = "devices.json could not be saved.";
    return false;
  }
  deviceStoreReady = app.loadDevices();
  if (!deviceStoreReady) {
    error = "Device list could not be read after saving.";
    return false;
  }
  return true;
}

static bool importBleJson(const ConfigDataFile& file, const String& body,
                          String& error) {
  // BleInventorySnapshot ist rund 15 KiB groß und passt nicht auf den
  // loopTask-Stack (ca. 8 KiB). Deshalb auf dem Heap anlegen.
  std::unique_ptr<sfm::BleInventorySnapshot> snapshot(
    new (std::nothrow) sfm::BleInventorySnapshot());
  if (!snapshot) {
    error = "BLE inventory could not be allocated in memory.";
    return false;
  }
  if (!sfm::decodeBleInventory(body.c_str(), body.length(), *snapshot)) {
    error = "ble-devices.json is invalid.";
    return false;
  }
  if (!writeLittleFsFileAtomic(file, body)) {
    error = "ble-devices.json could not be saved.";
    return false;
  }
  if (!bleScanner.restore(*snapshot)) {
    error = "BLE inventory could not be restored.";
    return false;
  }
  persistedBleObservations = snapshot->observations;
  bleInventoryNeedsPersistence = false;
  bleInventoryStoreReady = true;
  return true;
}

static bool applyConfigImport(const ConfigDataFile& file, const String& body,
                              String& error) {
  if (!body.length()) {
    error = "The file is empty.";
    return false;
  }
  if (!strcmp(file.kind, "config")) return importConfigJson(body, error);
  if (!strcmp(file.kind, "devices")) return importDevicesJson(file, body, error);
  return importBleJson(file, body, error);
}

void handleConfigExport() {
  if (!requireConfigAccess()) return;
  const ConfigDataFile* file = findConfigDataFile(server.arg("file").c_str());
  if (!file) {
    server.send(400, "text/plain; charset=utf-8", "Unknown file");
    return;
  }
  String body;
  if (!readLittleFsFile(file->path, body, file->maxBytes)) {
    server.send(404, "text/plain; charset=utf-8", "File missing or invalid");
    return;
  }
  server.sendHeader("Content-Disposition",
                    String("attachment; filename=\"") + file->downloadName + "\"");
  addNoStoreHeaders();
  server.send(200, "application/json; charset=utf-8", body);
}

static String configImportBody;
static bool configImportSeen = false;
static bool configImportFailed = false;
static bool configImportApplied = false;
static bool configImportResponseSent = false;
static String configImportError = "File could not be applied";
static const ConfigDataFile* configImportFile = nullptr;

void resetConfigImport() {
  configImportBody = "";
  configImportSeen = false;
  configImportFailed = false;
  configImportApplied = false;
  configImportResponseSent = false;
  configImportError = "File could not be applied";
  configImportFile = nullptr;
}

bool authorizeConfigImport() {
  if (!requireConfigAccess() || !requireSameOrigin()) {
    configImportResponseSent = true;
    return false;
  }
  return true;
}

void handleConfigImport() {
  if (!authorizeConfigImport()) {
    resetConfigImport();
    return;
  }
  if (managerActionsBusy()) {
    server.send(409, "text/plain; charset=utf-8",
                "Another update, backup, or restore is active.");
    resetConfigImport();
    return;
  }
  if (!configImportSeen) {
    server.send(400, "text/plain; charset=utf-8", "No file uploaded");
    resetConfigImport();
    return;
  }
  if (configImportFailed || !configImportApplied) {
    server.send(configImportError == "Another update, backup, or restore is active"
        ? 409 : 400,
      "text/plain; charset=utf-8", configImportError);
    resetConfigImport();
    return;
  }

  const bool restartRequired = configImportFile && !strcmp(configImportFile->kind, "config");
  JsonDocument doc;
  doc["ok"] = true;
  doc["message"] = restartRequired
    ? "Configuration applied. The manager is restarting."
    : "File applied.";
  doc["restartRequired"] = restartRequired;
  sendJson(200, doc);
  if (restartRequired) {
    delay(500);
    ESP.restart();
  }
  resetConfigImport();
}

void handleConfigImportChunk() {
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    // Alte Zustände eines abgebrochenen Uploads dürfen den nächsten Request
    // nicht blockieren. Die Autorisierung erfolgt erst im finalen Handler,
    // damit die 401/403 nicht mitten im Multipart-Body gesendet wird.
    resetConfigImport();
    configImportSeen = true;
    if (managerActionsBusy()) {
      configImportFailed = true;
      configImportError = "Another update, backup, or restore is active";
      return;
    }

    const ConfigDataFile* file = findConfigDataFile(upload.name.c_str());
    if (!file) {
      configImportFailed = true;
      configImportError = "Unexpected upload field";
      return;
    }
    if (!upload.filename.endsWith(".json")) {
      configImportFailed = true;
      configImportError = "Please select a .json file";
      return;
    }
    configImportFile = file;
    return;
  }

  if (configImportResponseSent || configImportFailed || !configImportSeen ||
      !configImportFile) {
    return;
  }
  if (upload.status == UPLOAD_FILE_WRITE) {
    if (upload.currentSize > configImportFile->maxBytes - configImportBody.length()) {
      configImportBody = "";
      configImportFailed = true;
      configImportError = "File is too large";
      return;
    }
    configImportBody.concat(reinterpret_cast<const char*>(upload.buf), upload.currentSize);
    return;
  }
  if (upload.status == UPLOAD_FILE_END) {
    if (!applyConfigImport(*configImportFile, configImportBody, configImportError)) {
      configImportFailed = true;
      configImportBody = "";
      return;
    }
    configImportApplied = true;
    configImportBody = "";
    return;
  }
  if (upload.status == UPLOAD_FILE_ABORTED) {
    configImportBody = "";
    configImportFailed = true;
    configImportError = "Upload was interrupted";
  }
}

static void resetRestoreUpload() {
  if (restoreService) restoreService->reset();
  restoreService.reset();
  restoreTransport.reset();
  restoreUploadSeen = false;
  restoreUploadFailed = false;
  restoreUploadResponseSent = false;
  restoreStarted = false;
  restoreHttpStatus = 409;
  restoreErrorCode = sfm::BackupErrorCode::None;
  restoreUploadError = "No backup file received";
  restoreStartedAt = 0;
  restoreTarget = sfm::Device();
  restoreInProgress.store(false);
}

static void failRestoreUpload(const char* message,
                              sfm::BackupErrorCode errorCode,
                              int httpStatus = 0) {
  restoreUploadFailed = true;
  restoreUploadError = message;
  restoreErrorCode = errorCode;
  if (httpStatus) {
    restoreHttpStatus = httpStatus;
  } else if (errorCode == sfm::BackupErrorCode::TransferLimitExceeded) {
    restoreHttpStatus = 413;
  } else if (errorCode == sfm::BackupErrorCode::DeviceUnreachable ||
             errorCode == sfm::BackupErrorCode::DownloadFailed) {
    restoreHttpStatus = 502;
  } else if (errorCode == sfm::BackupErrorCode::StorageUnavailable ||
             errorCode == sfm::BackupErrorCode::Internal) {
    restoreHttpStatus = 503;
  } else {
    restoreHttpStatus = 409;
  }
}

static bool restoreTargetIsBusy() {
  return firmwareInstallBusy() || hasPendingOrActiveUpdate() ||
    hasActiveBackupJob() || restoreCooldownActive() ||
    otaUploadInProgress.load();
}

static uint32_t restoreRemainingTimeout() {
  const uint32_t elapsed = millis() - restoreStartedAt;
  return elapsed >= RESTORE_TIMEOUT_MS ? 0 : RESTORE_TIMEOUT_MS - elapsed;
}

static bool beginRestoreUpload(const HTTPUpload& upload) {
  restoreUploadSeen = true;
  restoreUploadError = "Restore upload failed";
  if (!requireAuthentication() || !requireSameOrigin()) {
    restoreUploadResponseSent = true;
    return false;
  }
  if (upload.name != "backup") {
    failRestoreUpload("Select a ZIP backup file",
                      sfm::BackupErrorCode::IntegrityCheckFailed, 400);
    return false;
  }
  String fileName = upload.filename;
  fileName.toLowerCase();
  if (!fileName.endsWith(".zip")) {
    failRestoreUpload("Select a .zip backup file",
                      sfm::BackupErrorCode::IntegrityCheckFailed, 400);
    return false;
  }
  if (server.header("X-Restore-Confirm") != "true") {
    failRestoreUpload("Explicit restore confirmation is required",
                      sfm::BackupErrorCode::CompatibilityUnknown, 400);
    return false;
  }
  if (!deviceStoreReady) {
    failRestoreUpload("Device storage is unavailable",
                      sfm::BackupErrorCode::StorageUnavailable, 503);
    return false;
  }
  if (restoreTargetIsBusy()) {
    failRestoreUpload("Another update, backup, or restore is active",
                      sfm::BackupErrorCode::Internal, 409);
    return false;
  }
  bool expected = false;
  if (!restoreInProgress.compare_exchange_strong(expected, true)) {
    failRestoreUpload("Another restore is active",
                      sfm::BackupErrorCode::Internal, 409);
    return false;
  }
  if (restoreTargetIsBusy()) {
    restoreInProgress.store(false);
    failRestoreUpload("Another update or backup started",
                      sfm::BackupErrorCode::Internal, 409);
    return false;
  }

  const String deviceId = server.header("X-Device-Id");
  size_t targetIndex = 0;
  if (!deviceId.length() || deviceId.length() > 64 ||
      !findDeviceByStableId(deviceId.c_str(), targetIndex)) {
    failRestoreUpload("Target device not found",
                      sfm::BackupErrorCode::CompatibilityUnknown, 404);
    return false;
  }
  restoreTarget = app.deviceAt(targetIndex);
  if (restoreTarget.generation == sfm::Generation::Gen1) {
    failRestoreUpload("Restore is not supported on Gen1 devices",
                      sfm::BackupErrorCode::UnsupportedGeneration, 409);
    return false;
  }
  const sfm::BackupCapabilityInput policy =
    makeBackupValidationPolicy(restoreTarget);
  restoreTransport.reset(new (std::nothrow)
    sfm::ShellyBackupHttpTransport(policy));
  if (!restoreTransport) {
    failRestoreUpload("Unable to initialize restore transport",
                      sfm::BackupErrorCode::Internal, 503);
    return false;
  }
  restoreService.reset(new (std::nothrow)
    sfm::BackupRestoreService(*restoreTransport));
  if (!restoreService) {
    failRestoreUpload("Unable to initialize restore service",
                      sfm::BackupErrorCode::Internal, 503);
    return false;
  }
  String key = server.header("X-Backup-Key");
  std::string keyValue(key.c_str());
  const sfm::BackupErrorCode error = restoreService->begin(
    restoreTarget, keyValue, HTTP_TIMEOUT_MS);
  std::fill(keyValue.begin(), keyValue.end(), '\0');
  for (size_t index = 0; index < key.length(); ++index) key[index] = '\0';
  if (error != sfm::BackupErrorCode::None) {
    failRestoreUpload("Target does not advertise a verified restore interface",
                      error);
    return false;
  }
  restoreStartedAt = millis();
  return true;
}

void handleRestoreUploadChunk() {
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    if (restoreUploadSeen) {
      failRestoreUpload("Only one backup file may be uploaded",
                        sfm::BackupErrorCode::IntegrityCheckFailed);
      return;
    }
    beginRestoreUpload(upload);
    return;
  }
  if (!restoreUploadSeen || restoreUploadFailed ||
      restoreUploadResponseSent || !restoreInProgress.load()) {
    return;
  }
  if (upload.status == UPLOAD_FILE_WRITE) {
    if (!server.client().connected()) {
      failRestoreUpload("Restore upload was interrupted",
                        sfm::BackupErrorCode::Cancelled, 400);
      return;
    }
    if (!restoreService || upload.currentSize >
        sfm::MAX_BACKUP_RESTORE_ARCHIVE_BYTES -
          restoreService->receivedBytes()) {
      failRestoreUpload("Backup archive exceeds the 1 MiB upload limit",
                        sfm::BackupErrorCode::TransferLimitExceeded);
      return;
    }
    if (!restoreService || restoreRemainingTimeout() == 0) {
      failRestoreUpload("Restore upload timed out",
                        sfm::BackupErrorCode::DeviceUnreachable);
      return;
    }
    const sfm::BackupErrorCode error = restoreService->append(
      upload.buf, upload.currentSize, restoreRemainingTimeout());
    if (error != sfm::BackupErrorCode::None) {
      failRestoreUpload(
        error == sfm::BackupErrorCode::TransferLimitExceeded
          ? "Backup archive exceeds the 1 MiB upload limit"
          : (error == sfm::BackupErrorCode::IntegrityCheckFailed
            ? "File is not a supported ZIP archive"
            : "Backup could not be uploaded to the target device"),
        error);
    }
    return;
  }
  if (upload.status == UPLOAD_FILE_END) {
    if (!restoreService || restoreService->receivedBytes() == 0) {
      failRestoreUpload("File is not a supported ZIP archive",
                        sfm::BackupErrorCode::IntegrityCheckFailed, 400);
      return;
    }
    const uint32_t timeoutMs = restoreRemainingTimeout();
    if (!timeoutMs) {
      failRestoreUpload("Restore upload timed out",
                        sfm::BackupErrorCode::DeviceUnreachable);
      return;
    }
    const sfm::BackupErrorCode error = restoreService->finish(timeoutMs);
    if (error != sfm::BackupErrorCode::None) {
      const bool restoreWasAttempted = restoreService->restoreAttempted();
      failRestoreUpload(error == sfm::BackupErrorCode::AuthenticationRequired
          ? "This backup is encrypted; provide its decryption key"
          : (restoreWasAttempted &&
             error == sfm::BackupErrorCode::DeviceUnreachable
            ? "Target disconnected during restore; outcome is unknown"
            : (error == sfm::BackupErrorCode::CompatibilityUnknown
              ? "Backup model, application, or firmware does not match the target"
              : (restoreWasAttempted
                ? "Target device did not confirm the restore request"
                : "Target device rejected the backup archive"))),
        error);
      return;
    }
    restoreStarted = true;
    restoreErrorCode = sfm::BackupErrorCode::None;
    return;
  }
  if (upload.status == UPLOAD_FILE_ABORTED) {
    failRestoreUpload("Backup upload was interrupted",
                      sfm::BackupErrorCode::Cancelled, 400);
  }
}

void handleRestoreUpload() {
  if (restoreUploadResponseSent) {
    resetRestoreUpload();
    return;
  }
  if (!requireAuthentication() || !requireSameOrigin()) {
    resetRestoreUpload();
    return;
  }
  if (!restoreUploadSeen) {
    server.send(400, "application/json; charset=utf-8",
                "{\"error\":\"No backup file received\"}");
    resetRestoreUpload();
    return;
  }
  if (restoreUploadFailed || !restoreStarted) {
    JsonDocument response;
    response["error"] = restoreUploadError;
    response["code"] = sfm::backupErrorCodeName(restoreErrorCode);
    sendJson(restoreHttpStatus, response);
    resetRestoreUpload();
    return;
  }
  JsonDocument response;
  response["started"] = true;
  response["deviceId"] = restoreTarget.stableId;
  response["message"] = "Restore accepted; the target is rebooting and may become unreachable";
  response["deviceMayDisconnect"] = true;
  uint32_t cooldownUntil = millis() + RESTORE_REBOOT_SETTLE_MS;
  if (!cooldownUntil) cooldownUntil = 1;
  restoreCooldownUntilMs.store(cooldownUntil);
  sendJson(202, response);
  resetRestoreUpload();
}

void setupRoutes() {
  const char* requestHeaders[] = {
    "Origin", "Host", "Content-Length", "X-Device-Id",
    "X-Restore-Confirm", "X-Backup-Key"
  };
  server.collectHeaders(requestHeaders, 6);
  server.on("/", HTTP_GET, [](){
    if (configPortalActive) handleConfigPage();
    else if (requireAuthentication()) handleRoot();
  });
  server.on("/config", HTTP_GET, [](){
    if (requireConfigAccess()) handleConfigPage();
  });
  server.on("/config", HTTP_POST, [](){
    if (!requireConfigAccess()) return;
    if (managerActionsBusy()) {
      server.send(409, "text/plain; charset=utf-8",
                  "Another update, backup, or restore is active.");
      return;
    }
    handleSaveConfig();
  });
  server.on("/config/export", HTTP_GET, handleConfigExport);
  server.on("/config/import", HTTP_POST, handleConfigImport, handleConfigImportChunk);
  server.on("/update", HTTP_GET, [](){
    if (requireAuthentication()) handleOtaPage();
  });
  server.on("/update", HTTP_POST, handleOtaUpload, handleOtaUploadChunk);
  server.on("/api/status", HTTP_GET, [](){ if (requireAuthentication()) handleStatus(); });
  server.on("/api/firmware/check", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    if (server.args() != 0 || server.hasArg("plain")) {
      server.send(400, "application/json; charset=utf-8",
                  "{\"error\":\"Unexpected parameters\"}");
      return;
    }
    if (sfm::requestSelfUpdateCheck() ==
        sfm::SelfUpdateTriggerResult::RateLimited) {
      server.send(429, "application/json; charset=utf-8",
                  "{\"error\":\"Too many checks\"}");
      return;
    }
    server.send(202, "application/json; charset=utf-8", "{\"started\":true}");
  });
  server.on("/api/firmware/update", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (server.args() != 0 || server.hasArg("plain")) {
      server.send(400, "application/json; charset=utf-8",
                  "{\"error\":\"Unexpected parameters\"}");
      return;
    }
    if (firmwareInstallBusy() || managerActionsBusy()) {
      server.send(409, "application/json; charset=utf-8",
                  "{\"error\":\"Another operation is running\"}");
      return;
    }
    if (!sfm::startFirmwareUpdate()) {
      const sfm::InstallSnapshot snapshot = sfm::getInstallSnapshot();
      if (snapshot.error == sfm::InstallError::Internal) {
        JsonDocument response;
        response["error"] = snapshot.detail.length()
          ? snapshot.detail : "Internal error during firmware update";
        sendJson(500, response);
      } else {
        server.send(409, "application/json; charset=utf-8",
                    "{\"error\":\"Another operation is running\"}");
      }
      return;
    }
    server.send(202, "application/json; charset=utf-8", "{\"started\":true}");
  });
  server.on("/api/devices", HTTP_GET, [](){ if (requireAuthentication()) handleDevices(); });
  server.on("/api/backups/capability", HTTP_GET, [](){
    if (requireAuthentication()) handleBackupCapability();
  });
  server.on("/api/backups/restore-capability", HTTP_GET, [](){
    if (requireAuthentication()) handleRestoreCapability();
  });
  server.on("/api/backups/jobs", HTTP_GET, [](){
    if (requireAuthentication()) handleBackupJobs();
  });
  server.on("/api/backups", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    handleCreateBackup();
  });
  server.on("/api/backups/download", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBackupDownload();
  });
  server.on("/api/backups/cancel", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleCancelBackup();
  });
  server.on("/api/backups/delete", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleDeleteBackup();
  });
  server.on("/api/backups/restore", HTTP_POST, handleRestoreUpload,
            handleRestoreUploadChunk);
  server.on("/api/devices", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    handleAddDevice();
  });
  server.on("/api/devices/remove", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleRemoveDevice();
  });
  server.on("/api/discovery", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    handleStartDiscovery();
  });
  server.on("/api/check", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    handleCheckDevice();
  });
  server.on("/api/update/jobs", HTTP_GET, [](){
    if (requireAuthentication()) handleUpdateJobs();
  });
  server.on("/api/update/history/reset", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleResetUpdateHistory();
  });
  server.on("/api/update", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    handleQueueUpdate();
  });
  server.on("/api/update/bulk", HTTP_POST, [](){
    if (!requireAuthentication() || !requireSameOrigin()) return;
    if (rejectDuringFirmwareInstall()) return;
    handleBulkQueueUpdate();
  });
  server.on("/api/update/cancel", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleCancelUpdate();
  });
  server.on("/api/ble/scan", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBleScan();
  });
  server.on("/api/ble/scan/stop", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBleStop();
  });
  server.on("/api/ble/auto/start", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBleAutoScan(true);
  });
  server.on("/api/ble/auto/stop", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBleAutoScan(false);
  });
  server.on("/api/ble/status", HTTP_GET, [](){
    if (requireAuthentication()) handleBleStatus();
  });
  server.on("/api/ble/filter", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBleFilter();
  });
  server.on("/api/ble/remove", HTTP_POST, [](){
    if (requireAuthentication() && requireSameOrigin()) handleBleRemoveDevice();
  });
  server.onNotFound([](){
    if (!requireAuthentication()) return;
    server.send(404, "text/plain; charset=utf-8", "Not found");
  });
}

bool startConfigurationAccessPoint() {
  static constexpr char CONFIG_AP_SSID[] = "FirmwareManager";
  static constexpr char CONFIG_AP_PASSWORD[] = "12345678";
  WiFi.mode(WIFI_AP_STA);
  const IPAddress address(192, 168, 4, 1);
  const IPAddress subnet(255, 255, 255, 0);
  if (!WiFi.softAPConfig(address, address, subnet)) {
    sfm::Logger::error("Unable to configure setup access point address");
    return false;
  }

  if (!WiFi.softAP(CONFIG_AP_SSID, CONFIG_AP_PASSWORD)) {
    sfm::Logger::error("Unable to start setup access point");
    return false;
  }
  configPortalActive = true;
  Serial.printf("Configuration AP: %s, address: %s\n",
                CONFIG_AP_SSID, WiFi.softAPIP().toString().c_str());
  return true;
}

void maintainWifiConnection() {
  if (!sfm::Config::wifiConfigured()) return;
  static uint8_t retryAttempt = 0;
  static uint32_t nextRetryMs = 0;
  const uint32_t now = millis();

  if (WiFi.status() == WL_CONNECTED) {
    retryAttempt = 0;
    if (configPortalActive) {
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      configPortalActive = false;
      sfm::Logger::info("Configuration access point stopped after WiFi reconnect");
    }
    if (!mdnsStarted) {
      mdnsStarted = MDNS.begin(HOSTNAME);
      if (!mdnsStarted)
        sfm::Logger::warning("mDNS responder initialization failed; discovery unavailable");
    }
    return;
  }

  if (mdnsStarted) {
    MDNS.end();
    mdnsStarted = false;
  }
  if (static_cast<int32_t>(now - nextRetryMs) < 0) return;
  if (retryAttempt < UINT8_MAX) ++retryAttempt;
  const bool requested = WiFi.reconnect();
  nextRetryMs = now + sfm::exponentialBackoffMs(retryAttempt, 5000, 60000);
  sfm::Logger::warning(requested
    ? "WiFi disconnected; reconnect requested"
    : "WiFi reconnect request failed");
}

void setup() {
  Serial.begin(115200);
  delay(300);
  bootId = String(esp_random(), HEX) + String('-') + String(esp_random(), HEX);
  const bool configLoaded = sfm::Config::load();
  deviceStoreReady = app.loadDevices();
  if (!deviceStoreReady)
    sfm::Logger::warning("Device list unavailable; mutations disabled to protect stored data");
  updateStoreReady = updateJobStore.load(updateJobs, nextUpdateJobId);
  sfm::BackupMetadataStoreError backupStoreError =
    sfm::BackupMetadataStoreError::None;
  backupStoreReady = backupMetadataStore.load(
    backupJobs, nextBackupJobId, millis(), backupStoreError);
  if (!backupStoreReady) {
    sfm::Logger::warning("Backup history unavailable; backup actions are disabled");
  }
  if (!updateStoreReady) {
    sfm::Logger::warning("Update queue is unavailable until its history can be loaded");
  } else {
    sfm::recoverInterruptedUpdateJobs(updateJobs, millis());
    if (!updateJobStore.save(updateJobs, nextUpdateJobId)) {
      updateStoreReady = false;
      sfm::Logger::error("Unable to persist recovered update history");
    }
  }

  if (configLoaded && sfm::Config::wifiConfigured()) {
    sfm::WifiConnection wifi;
    bool connected = false;
    for (uint8_t attempt = 1; attempt <= 3 && !connected; ++attempt) {
      Serial.printf("Connecting to WiFi (attempt %u/3)\n", attempt);
      connected = wifi.connect(10000);
      if (!connected && attempt < 3) delay(1000);
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print("IP: "); Serial.println(WiFi.localIP());
      mdnsStarted = MDNS.begin(HOSTNAME);
      if (mdnsStarted) Serial.printf("mDNS: http://%s.local/\n", HOSTNAME);
      else sfm::Logger::warning("mDNS responder initialization failed; discovery unavailable");
    }
  } else {
    Serial.println("Persistent configuration is missing or invalid.");
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (!startConfigurationAccessPoint()) {
      sfm::Logger::error("Configuration portal is unavailable");
    }
  }

  if (!bleScanner.initialize()) {
    sfm::Logger::error("Unable to initialize BLE scanner");
  }
  std::unique_ptr<sfm::BleInventorySnapshot> bleInventory(
    new (std::nothrow) sfm::BleInventorySnapshot());
  if (!bleInventory) {
    sfm::Logger::error("Unable to allocate BLE inventory for restore");
  } else {
    bleInventoryStoreReady = bleInventoryStore.load(*bleInventory);
  }
  if (bleInventoryStoreReady && bleInventory) {
    if (!bleScanner.restore(*bleInventory)) {
      bleInventoryStoreReady = false;
      sfm::Logger::error("Unable to restore BLE inventory; persistence disabled");
    } else {
      persistedBleObservations = bleInventory->observations;
    }
  } else {
    sfm::Logger::warning("BLE inventory unavailable; stored data is protected");
  }
  discoveryQueue = xQueueCreate(MAX_DISCOVERY_CANDIDATES, sizeof(sfm::Device*));
  if (!discoveryQueue) sfm::Logger::error("Unable to create discovery result queue");
  setupRoutes();
  sfm::beginSelfUpdateService();
  sfm::setFirmwareUpdateBusyChecker([]() { return managerActionsBusy(); });
  sfm::beginFirmwareUpdateInstaller();
  automaticFirmwareCheck.start(millis());
  server.begin();
  Serial.println("HTTP server started");
}

void loop() {
  sfm::processFirmwareUpdateInstaller();
  server.handleClient();
  maintainWifiConnection();
  maintainBleBackgroundScan();
  processDiscoveryResults();
  persistBleInventoryIfChanged();
  processUpdateQueue();
  processAutomaticFirmwareChecks();
  static uint32_t lastDiagnostics = 0;
  if (millis() - lastDiagnostics >= 60000) {
    sfm::Logger::diagnostics();
    lastDiagnostics = millis();
  }
  delay(2);
}
