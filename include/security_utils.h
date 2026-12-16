#pragma once

#include <cstddef>
#include <cstdint>

namespace sfm {

enum class ContentLengthResult : uint8_t {
  Valid,
  Missing,
  Invalid,
  TooLarge
};

inline ContentLengthResult parseContentLength(const char* value, size_t maxLength,
                                              size_t& length) {
  if (!value || !value[0]) return ContentLengthResult::Missing;
  size_t parsed = 0;
  for (const char* current = value; *current; ++current) {
    if (*current < '0' || *current > '9') return ContentLengthResult::Invalid;
    const size_t digit = static_cast<size_t>(*current - '0');
    if (parsed > (static_cast<size_t>(-1) - digit) / 10)
      return ContentLengthResult::TooLarge;
    parsed = parsed * 10 + digit;
    if (parsed > maxLength) return ContentLengthResult::TooLarge;
  }
  length = parsed;
  return ContentLengthResult::Valid;
}

inline bool credentialsConfigured(const char* username, const char* password) {
  if (!username || !password || !username[0] || !password[0]) return false;
  size_t passwordLength = 0;
  while (password[passwordLength]) ++passwordLength;
  if (passwordLength < 5) return false;

  const char placeholder[] = "CHANGE_ME";
  size_t i = 0;
  while (username[i] && placeholder[i] && username[i] == placeholder[i]) ++i;
  return !(username[i] == '\0' && placeholder[i] == '\0');
}

inline bool isValidIpv4(const char* value) {
  if (!value || !value[0]) return false;
  unsigned int part = 0;
  unsigned int digits = 0;
  unsigned int parts = 0;

  for (const char* current = value;; ++current) {
    const char c = *current;
    if (c >= '0' && c <= '9') {
      part = part * 10 + static_cast<unsigned int>(c - '0');
      if (++digits > 3 || part > 255) return false;
    } else if (c == '.' || c == '\0') {
      if (!digits || ++parts > 4) return false;
      part = 0;
      digits = 0;
      if (c == '\0') return parts == 4;
    } else {
      return false;
    }
  }
}

inline bool isValidLabel(const char* value, size_t maxLength) {
  if (!value || !value[0]) return false;
  size_t length = 0;
  for (; value[length]; ++length) {
    const unsigned char c = static_cast<unsigned char>(value[length]);
    if (length >= maxLength || c < 0x20 || c == 0x7f) return false;
  }
  return length > 0;
}

inline bool parseDeviceIndex(const char* value, size_t deviceCount, size_t& index) {
  if (!value || !value[0]) return false;
  size_t parsed = 0;
  for (const char* current = value; *current; ++current) {
    if (*current < '0' || *current > '9') return false;
    const size_t digit = static_cast<size_t>(*current - '0');
    if (parsed > (static_cast<size_t>(-1) - digit) / 10) return false;
    parsed = parsed * 10 + digit;
  }
  if (parsed >= deviceCount) return false;
  index = parsed;
  return true;
}

inline bool accessAllowed(bool credentialsAreConfigured, bool authenticated) {
  return credentialsAreConfigured && authenticated;
}

inline bool managerOperationAllowed(bool firmwareUpdateBusy,
                                    bool deviceUpdateBusy,
                                    bool backupBusy) {
  return !firmwareUpdateBusy && !deviceUpdateBusy && !backupBusy;
}

inline bool isSameOrigin(const char* origin, const char* host) {
  const char prefix[] = "http://";
  if (!origin || !host || !host[0]) return false;
  for (size_t i = 0; prefix[i]; ++i) {
    if (origin[i] != prefix[i]) return false;
  }
  const char* originHost = origin + sizeof(prefix) - 1;
  size_t originLength = 0;
  while (originHost[originLength]) ++originLength;
  size_t hostLength = 0;
  while (host[hostLength]) ++hostLength;
  if (hostLength >= 3 && host[hostLength - 3] == ':' &&
      host[hostLength - 2] == '8' && host[hostLength - 1] == '0') {
    hostLength -= 3;
  }
  if (!hostLength || originLength != hostLength) return false;
  for (size_t i = 0; i < hostLength; ++i) {
    char originChar = originHost[i];
    char hostChar = host[i];
    if (originChar >= 'A' && originChar <= 'Z') originChar += 'a' - 'A';
    if (hostChar >= 'A' && hostChar <= 'Z') hostChar += 'a' - 'A';
    if (originChar != hostChar) return false;
  }
  return true;
}

}  // namespace sfm
