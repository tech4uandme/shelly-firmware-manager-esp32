#include "firmware_update_metadata.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#include <cstring>

#include "mbedtls/base64.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"

#ifndef SELF_UPDATE_METADATA_URL
#error "SELF_UPDATE_METADATA_URL in build_flags definieren"
#endif

// per board_build.embed_txtfiles eingebettet (nullterminiert).
// Bewusst derselbe Key wie in license_check.cpp (siehe Step 0 / Hauptplan).
extern const char pubkey_pem[] asm("_binary_src_license_pub_pem_start");

namespace {

constexpr size_t MAX_SIGNATURE_BYTES = 96;   // wie in license_check.cpp
constexpr size_t SHA256_BYTES = 32;

MetadataResult failure(MetadataError error, int httpStatus = 0) {
  MetadataResult result;
  result.error = error;
  result.detail = metadataErrorDetail(error, httpStatus);
  return result;
}

bool isLinePadding(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Whitespace und CR an den Zeilenenden entfernen. Die verbleibende Payload
// wird bytegenau signiert und an den Parser uebergeben.
String trimLine(const String& line) {
  size_t begin = 0;
  size_t end = line.length();
  while (begin < end && isLinePadding(line.charAt(begin))) ++begin;
  while (end > begin && isLinePadding(line.charAt(end - 1))) --end;
  return line.substring(begin, end);
}

bool splitMetadataBody(const String& body, String& payload,
                       String& signature) {
  const int firstNewline = body.indexOf('\n');
  if (firstNewline < 0) return false;

  payload = trimLine(body.substring(0, firstNewline));
  const int secondNewline = body.indexOf('\n', firstNewline + 1);
  const String signatureLine = secondNewline < 0
    ? body.substring(firstNewline + 1)
    : body.substring(firstNewline + 1, secondNewline);
  signature = trimLine(signatureLine);

  // Genau zwei Zeilen. Ein einzelnes abschliessendes '\n' ist erlaubt,
  // jede weitere Zeile (auch eine Leerzeile) ist ein Formatfehler.
  if (secondNewline >= 0 &&
      body.substring(secondNewline + 1).length() != 0) {
    return false;
  }
  return payload.length() > 0 && signature.length() > 0;
}

// Temporaere lokale Duplizierung der mbedtls-Pruefung aus license_check.cpp;
// Step 7 konsolidiert beide Pfade (optional mit eigenem Update-Key).
bool verifySignature(const String& payload, const String& signatureB64) {
  uint8_t signature[MAX_SIGNATURE_BYTES];
  size_t signatureLength = 0;
  if (signatureB64.length() == 0 ||
      mbedtls_base64_decode(signature, sizeof(signature), &signatureLength,
                            reinterpret_cast<const uint8_t*>(
                              signatureB64.c_str()),
                            signatureB64.length()) != 0) {
    return false;
  }

  uint8_t hash[SHA256_BYTES];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                 reinterpret_cast<const uint8_t*>(payload.c_str()),
                 payload.length(), hash) != 0) {
    return false;
  }

  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  const bool ok =
    mbedtls_pk_parse_public_key(&pk,
      reinterpret_cast<const uint8_t*>(pubkey_pem),
      std::strlen(pubkey_pem) + 1) == 0 &&
    mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash),
                      signature, signatureLength) == 0;
  mbedtls_pk_free(&pk);
  return ok;
}

// Liest den Body mit fester Obergrenze. Bei bekannter Content-Length wird
// genau diese Anzahl gelesen, damit ein Keep-Alive-Socket nicht bis zum
// Timeout waiting muss.
bool readBody(HTTPClient& http, String& body, MetadataResult& result) {
  const int contentLength = http.getSize();
  if (contentLength > static_cast<int>(MAX_METADATA_BYTES)) {
    result = failure(MetadataError::TooLarge);
    return false;
  }

  const bool hasKnownLength = contentLength >= 0;
  size_t remaining = hasKnownLength
    ? static_cast<size_t>(contentLength)
    : MAX_METADATA_BYTES + 1;

  body.clear();
  body.reserve(MAX_METADATA_BYTES + 1);
  Stream& stream = http.getStream();

  while (remaining > 0) {
    const int value = stream.read();
    if (value < 0) break;
    if (body.length() >= MAX_METADATA_BYTES) {
      result = failure(MetadataError::TooLarge);
      return false;
    }
    body += static_cast<char>(value);
    if (hasKnownLength) --remaining;
  }

  if (hasKnownLength && remaining > 0) {
    result = failure(MetadataError::InvalidFormat);
    return false;
  }
  return true;
}

MetadataError errorForField(sfm::firmware_update::MetadataField field) {
  using sfm::firmware_update::MetadataField;
  switch (field) {
    case MetadataField::Version: return MetadataError::VersionInvalid;
    case MetadataField::Url:
    case MetadataField::Page: return MetadataError::UrlInvalid;
    case MetadataField::Hash: return MetadataError::HashInvalid;
    case MetadataField::None:
    case MetadataField::Format:
    case MetadataField::Size:
    default: return MetadataError::InvalidFormat;
  }
}

}  // namespace

String metadataErrorDetail(MetadataError error, int httpStatus) {
  switch (error) {
    case MetadataError::WifiOffline:
      return F("Keine WLAN-Verbindung");
    case MetadataError::HttpStatus:
      if (httpStatus > 0) {
        return String(F("Update-Informationen nicht erreichbar (HTTP ")) +
                     httpStatus + ")";
      }
      return F("Update-Informationen nicht erreichbar");
    case MetadataError::TooLarge:
      return F("Update-Informationen zu groß");
    case MetadataError::InvalidFormat:
      return F("Update-Informationen ungültig");
    case MetadataError::BadSignature:
      return F("Signatur der Update-Informationen ungültig");
    case MetadataError::VersionInvalid:
      return F("Update-Informationen ungültig (Version)");
    case MetadataError::UrlInvalid:
      return F("Update-Informationen ungültig (URL)");
    case MetadataError::HashInvalid:
      return F("Update-Informationen ungültig (Hash)");
    case MetadataError::NotNewer:
      return F("Keine neuere Firmware verfügbar");
    case MetadataError::None:
    default:
      return String();
  }
}

MetadataResult fetchCurrentMetadata() {
  if (WiFi.status() != WL_CONNECTED) return failure(MetadataError::WifiOffline);

  WiFiClientSecure client;
  client.setInsecure();   // Echtheit kommt aus der Signatur, nicht aus TLS.

  HTTPClient http;
  http.setTimeout(8000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);

  if (!http.begin(client, SELF_UPDATE_METADATA_URL)) {
    http.end();
    return failure(MetadataError::HttpStatus);
  }

  // Redirects are disabled above; a 3xx therefore lands here and is rejected
  // as HttpStatus instead of being followed to another host (step 7.4).
  const int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return failure(MetadataError::HttpStatus, code);
  }

  String body;
  MetadataResult readResult;
  const bool bodyOk = readBody(http, body, readResult);
  http.end();
  if (!bodyOk) return readResult;

  String payload;
  String signature;
  if (!splitMetadataBody(body, payload, signature)) {
    return failure(MetadataError::InvalidFormat);
  }
  if (!verifySignature(payload, signature)) {
    return failure(MetadataError::BadSignature);
  }

  MetadataResult result;
  sfm::firmware_update::MetadataField field =
    sfm::firmware_update::MetadataField::None;
  std::string parserError;
  if (!sfm::firmware_update::parseMetadataPayload(
        payload.c_str(), result.info, parserError, &field)) {
    result.error = errorForField(field);
    result.detail = metadataErrorDetail(result.error);
    return result;
  }

  result.ok = true;
  return result;
}
