#pragma once

#include <Arduino.h>

#include "firmware_update_model.h"

// ESP32-only: HTTPS + signature verification for /downloads/current.txt.
// Not part of [env:native]; the portable domain logic lives in
// firmware_update_model.h.

static constexpr size_t MAX_METADATA_BYTES = 2048;

enum class MetadataError {
  None, WifiOffline, HttpStatus, TooLarge, InvalidFormat, BadSignature,
  VersionInvalid, UrlInvalid, HashInvalid, NotNewer
};

struct MetadataResult {
  bool ok = false;
  sfm::firmware_update::UpdateInfo info;
  MetadataError error = MetadataError::None;
  // Short German message for Serial/UI. Empty on success; never contains the
  // raw URL, payload or signature.
  String detail;
};

// Blocking HTTP call (max. 8 s). No LittleFS writes, no caching. Step 3 runs
// this in a background task. NotNewer is defined here but only evaluated in
// Step 3; a successful read of an older version still returns ok = true.
MetadataResult fetchCurrentMetadata();

// User-facing text for an error class. httpStatus is only used for HttpStatus.
String metadataErrorDetail(MetadataError error, int httpStatus = 0);
