#include "firmware_update_model.h"

#include <cstddef>
#include <string>

namespace sfm {
namespace firmware_update {
namespace {

constexpr char kSeparator = ';';
constexpr char kAssignment = '=';
constexpr size_t kSha256HexLength = 64;

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool isLowerHex(char c) {
  return isDigit(c) || (c >= 'a' && c <= 'f');
}

bool isPrereleaseChar(char c) {
  return isDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
    c == '.' || c == '-';
}

bool parseNumber(const std::string& text, size_t begin, size_t end,
                 uint16_t& out) {
  if (begin >= end) return false;
  if (end - begin > 1 && text[begin] == '0') return false;
  uint32_t value = 0;
  for (size_t i = begin; i < end; ++i) {
    if (!isDigit(text[i])) return false;
    value = value * 10 + static_cast<uint32_t>(text[i] - '0');
    if (value > 65535) return false;
  }
  out = static_cast<uint16_t>(value);
  return true;
}

bool isNumericIdentifier(const std::string& value) {
  if (value.empty()) return false;
  for (char c : value) {
    if (!isDigit(c)) return false;
  }
  return true;
}

int compareNumericIdentifiers(const std::string& a, const std::string& b) {
  size_t ai = 0;
  size_t bi = 0;
  while (ai < a.size() && a[ai] == '0') ++ai;
  while (bi < b.size() && b[bi] == '0') ++bi;
  const size_t aLength = a.size() - ai;
  const size_t bLength = b.size() - bi;
  if (aLength != bLength) return aLength < bLength ? -1 : 1;
  for (size_t i = 0; i < aLength; ++i) {
    if (a[ai + i] != b[bi + i]) return a[ai + i] < b[bi + i] ? -1 : 1;
  }
  return 0;
}

int compareIdentifier(const std::string& a, const std::string& b) {
  const bool aNumeric = isNumericIdentifier(a);
  const bool bNumeric = isNumericIdentifier(b);
  if (aNumeric && bNumeric) return compareNumericIdentifiers(a, b);
  if (aNumeric != bNumeric) return aNumeric ? -1 : 1;
  const int result = a.compare(b);
  return result < 0 ? -1 : (result > 0 ? 1 : 0);
}

struct PrereleasePart {
  size_t begin;
  size_t end;
};

PrereleasePart nextPart(const std::string& text, size_t begin) {
  const size_t end = text.find('.', begin);
  return {begin, end == std::string::npos ? text.size() : end};
}

int comparePrerelease(const std::string& a, const std::string& b) {
  size_t ai = 0;
  size_t bi = 0;
  while (ai < a.size() || bi < b.size()) {
    const PrereleasePart aPart = nextPart(a, ai);
    const PrereleasePart bPart = nextPart(b, bi);
    const std::string aId = a.substr(aPart.begin, aPart.end - aPart.begin);
    const std::string bId = b.substr(bPart.begin, bPart.end - bPart.begin);
    const int result = compareIdentifier(aId, bId);
    if (result != 0) return result;
    ai = aPart.end < a.size() ? aPart.end + 1 : aPart.end;
    bi = bPart.end < b.size() ? bPart.end + 1 : bPart.end;
  }
  return 0;
}

bool splitAuthority(const std::string& url, const char* scheme,
                    std::string& authority, std::string& path) {
  const std::string prefix(scheme);
  if (url.compare(0, prefix.size(), prefix) != 0) return false;
  if (url.find('?') != std::string::npos ||
      url.find('#') != std::string::npos) {
    return false;
  }
  const size_t authorityEnd = url.find('/', prefix.size());
  if (authorityEnd == std::string::npos) return false;
  authority = url.substr(prefix.size(), authorityEnd - prefix.size());
  path = url.substr(authorityEnd);
  return true;
}

bool isOfficialHost(const std::string& authority) {
  return authority == UPDATE_HOST || authority == UPDATE_ALT_HOST;
}

bool isAllowedReleasePage(const std::string& page, const std::string& version) {
  SemVersion parsed;
  if (!parseVersion(version, parsed)) return false;
  std::string authority;
  std::string path;
  if (!splitAuthority(page, "https://", authority, path)) return false;
  if (!isOfficialHost(authority)) return false;
  return path == std::string(
    "/tech4uandme/shelly-firmware-manager-esp32/releases/tag/v") +
    version;
}

bool parseSize(const std::string& text, uint32_t& out) {
  uint32_t value = 0;
  for (char c : text) {
    if (!isDigit(c)) return false;
    const uint32_t digit = static_cast<uint32_t>(c - '0');
    if (value > (MAX_FIRMWARE_SIZE_BYTES - digit) / 10) return false;
    value = value * 10 + digit;
  }
  if (value == 0 || value > MAX_FIRMWARE_SIZE_BYTES) return false;
  out = value;
  return true;
}

MetadataField fieldForKey(const std::string& key) {
  if (key == "version") return MetadataField::Version;
  if (key == "url") return MetadataField::Url;
  if (key == "sha256") return MetadataField::Hash;
  if (key == "size") return MetadataField::Size;
  if (key == "page") return MetadataField::Page;
  return MetadataField::Format;
}

void setInvalidField(MetadataField* out, MetadataField value) {
  if (out) *out = value;
}

}  // namespace

bool parseVersion(const std::string& text, SemVersion& out) {
  const size_t firstDot = text.find('.');
  if (firstDot == std::string::npos) return false;
  const size_t secondDot = text.find('.', firstDot + 1);
  if (secondDot == std::string::npos) return false;

  const size_t patchBegin = secondDot + 1;
  const size_t hyphen = text.find('-', patchBegin);
  const size_t patchEnd = hyphen == std::string::npos ? text.size() : hyphen;
  if (text.find('.', patchBegin) < patchEnd) return false;

  SemVersion parsed;
  if (!parseNumber(text, 0, firstDot, parsed.major) ||
      !parseNumber(text, firstDot + 1, secondDot, parsed.minor) ||
      !parseNumber(text, patchBegin, patchEnd, parsed.patch)) {
    return false;
  }

  if (hyphen != std::string::npos) {
    const size_t prereleaseBegin = hyphen + 1;
    if (prereleaseBegin >= text.size()) return false;
    for (size_t i = prereleaseBegin; i < text.size(); ++i) {
      if (!isPrereleaseChar(text[i])) return false;
    }
    parsed.prerelease = text.substr(prereleaseBegin);
  }

  out = parsed;
  return true;
}

int compareVersions(const SemVersion& a, const SemVersion& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  if (a.prerelease.empty() && b.prerelease.empty()) return 0;
  if (a.prerelease.empty()) return 1;
  if (b.prerelease.empty()) return -1;
  return comparePrerelease(a.prerelease, b.prerelease);
}

bool isUpdateAvailable(const SemVersion& current, const SemVersion& latest) {
  if (!current.prerelease.empty() || !latest.prerelease.empty()) return false;
  return compareVersions(latest, current) > 0;
}

bool buildFirmwareUrl(const std::string& version, std::string& out) {
  SemVersion parsed;
  if (!parseVersion(version, parsed)) return false;
  out = std::string("https://") + UPDATE_HOST +
    "/tech4uandme/shelly-firmware-manager-esp32/releases/download/v" +
    version + "/firmware.bin";
  return true;
}

bool isAllowedFirmwareUrl(const std::string& url, const std::string& version) {
  SemVersion parsed;
  if (!parseVersion(version, parsed)) return false;
  std::string authority;
  std::string path;
  if (!splitAuthority(url, "https://", authority, path)) return false;
  if (!isOfficialHost(authority)) return false;
  return path == std::string(
    "/tech4uandme/shelly-firmware-manager-esp32/releases/download/v") +
    version + "/firmware.bin";
}

bool parseMetadataPayload(const std::string& line, UpdateInfo& out,
                          std::string& error, MetadataField* invalidField) {
  error.clear();
  if (invalidField) *invalidField = MetadataField::None;

  std::string versionText;
  std::string url;
  std::string sha256;
  std::string sizeText;
  std::string page;
  bool hasVersion = false;
  bool hasUrl = false;
  bool hasSha256 = false;
  bool hasSize = false;
  bool hasPage = false;

  size_t start = 0;
  while (true) {
    const size_t end = line.find(kSeparator, start);
    const std::string field =
      line.substr(start, end == std::string::npos ? end : end - start);
    const size_t assignment = field.find(kAssignment);
    if (assignment == std::string::npos ||
        field.find(kAssignment, assignment + 1) != std::string::npos) {
      error = "Ungültiges Metadatenformat: Feld ohne gültiges '='.";
      setInvalidField(invalidField, MetadataField::Format);
      return false;
    }
    const std::string key = field.substr(0, assignment);
    const std::string value = field.substr(assignment + 1);
    if (key.empty()) {
      error = "Ungültiges Metadatenformat: leerer Feldname.";
      setInvalidField(invalidField, MetadataField::Format);
      return false;
    }
    if (value.empty()) {
      error = "Leerer Wert für Feld '" + key + "'.";
      setInvalidField(invalidField, fieldForKey(key));
      return false;
    }

    bool* present = nullptr;
    std::string* target = nullptr;
    if (key == "version") {
      present = &hasVersion;
      target = &versionText;
    } else if (key == "url") {
      present = &hasUrl;
      target = &url;
    } else if (key == "sha256") {
      present = &hasSha256;
      target = &sha256;
    } else if (key == "size") {
      present = &hasSize;
      target = &sizeText;
    } else if (key == "page") {
      present = &hasPage;
      target = &page;
    } else {
      error = "Unbekanntes Feld '" + key + "' in Update-Informationen.";
      setInvalidField(invalidField, MetadataField::Format);
      return false;
    }
    if (*present) {
      error = "Doppeltes Feld '" + key + "' in Update-Informationen.";
      setInvalidField(invalidField, fieldForKey(key));
      return false;
    }
    *present = true;
    *target = value;

    if (end == std::string::npos) break;
    start = end + 1;
  }

  if (!hasVersion || !hasUrl || !hasSha256 || !hasSize || !hasPage) {
    error = "Unvollständige Update-Informationen: Feld fehlt.";
    setInvalidField(invalidField, MetadataField::Format);
    return false;
  }

  UpdateInfo parsed;
  if (!parseVersion(versionText, parsed.version)) {
    error = "Ungültige Version in Update-Informationen: " + versionText;
    setInvalidField(invalidField, MetadataField::Version);
    return false;
  }
  if (!isAllowedFirmwareUrl(url, versionText)) {
    error = "Ungültige Firmware-URL in Update-Informationen.";
    setInvalidField(invalidField, MetadataField::Url);
    return false;
  }
  if (sha256.size() != kSha256HexLength) {
    error = "Ungültiger SHA-256-Hash in Update-Informationen.";
    setInvalidField(invalidField, MetadataField::Hash);
    return false;
  }
  for (char c : sha256) {
    if (!isLowerHex(c)) {
      error = "Ungültiger SHA-256-Hash in Update-Informationen.";
      setInvalidField(invalidField, MetadataField::Hash);
      return false;
    }
  }
  uint32_t size = 0;
  if (!parseSize(sizeText, size)) {
    error = "Ungültige Größe in Update-Informationen.";
    setInvalidField(invalidField, MetadataField::Size);
    return false;
  }
  if (!isAllowedReleasePage(page, versionText)) {
    error = "Ungültige Release-Seite in Update-Informationen.";
    setInvalidField(invalidField, MetadataField::Page);
    return false;
  }

  parsed.versionText = versionText;
  parsed.url = url;
  parsed.sha256 = sha256;
  parsed.size = size;
  parsed.releasePage = page;
  out = parsed;
  return true;
}

}  // namespace firmware_update
}  // namespace sfm
