#pragma once

#include <cstdint>
#include <string>

namespace sfm {
namespace firmware_update {

// One OTA app slot in ota_4mb.csv: 0x1E0000 bytes.
static constexpr uint32_t MAX_FIRMWARE_SIZE_BYTES = 1966080;
static constexpr const char* UPDATE_HOST = "spottracker.de";
static constexpr const char* UPDATE_ALT_HOST = "www.spottracker.de";

struct SemVersion {
  uint16_t major = 0;
  uint16_t minor = 0;
  uint16_t patch = 0;
  std::string prerelease;  // leer = stabil
};

struct UpdateInfo {
  SemVersion version;
  std::string versionText;
  std::string url;
  std::string sha256;
  uint32_t size = 0;
  std::string releasePage;
};

// Which field made parseMetadataPayload() fail. Enables callers to map a
// parser failure to a stable error class without inspecting the German text.
enum class MetadataField {
  None, Format, Version, Url, Hash, Size, Page
};

// Strict X.Y.Z[-prerelease], matching the VERSION regex. No build metadata.
bool parseVersion(const std::string& text, SemVersion& out);

// major -> minor -> patch -> prerelease; a prerelease is lower than the
// corresponding stable version.
int compareVersions(const SemVersion& a, const SemVersion& b);

// Only newer stable releases are offered. Pre-releases are deliberately
// excluded in both directions (see step 1 test matrix).
bool isUpdateAvailable(const SemVersion& current, const SemVersion& latest);

bool buildFirmwareUrl(const std::string& version, std::string& out);
bool isAllowedFirmwareUrl(const std::string& url, const std::string& version);

// current.txt has deliberately no "schema" field: unknown fields are rejected
// instead of being versioned. A later schema needs a new field plus a version
// check (see step 1.6 / step 6). On failure, out is left unchanged and error
// receives a short German message for Serial/UI. If invalidField is non-null,
// it receives the concrete field (or Format for structural errors).
bool parseMetadataPayload(const std::string& line, UpdateInfo& out,
                          std::string& error,
                          MetadataField* invalidField = nullptr);

}  // namespace firmware_update
}  // namespace sfm
