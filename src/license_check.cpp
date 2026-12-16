#include "license_check.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <time.h>
#include <esp_sntp.h>
#include <lwip/ip_addr.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "mbedtls/pk.h"
#include "mbedtls/md.h"
#include "mbedtls/base64.h"

#ifndef LICENSE_URL
#error "LICENSE_URL in build_flags definieren"
#endif
#ifndef LICENSE_FW_MAJOR
#define LICENSE_FW_MAJOR 1
#endif

// Die Ablaufzeit wird als Unix-Timestamp (UTC) gespeichert und ueber die API
// an die Web-UI geliefert. Dort formatiert toLocaleString() den Wert in der
// lokalen Zeitzone des Browsers. Deshalb darf die Firmware keine feste
// Region-Zeitzone (CET/CEST) setzen: localtime()-Aufrufe auf dem Geraet
// wuerden sonst eine Zone annehmen, die nicht ueberall passt.
// Neutraler Default = UTC0 (POSIX-TZ ohne Offset/DST). Wer auf dem Geraet
// doch lokale Zeit braucht, kann LICENSE_TZ per build_flag ueberschreiben,
// z. B. LICENSE_TZ="CET-1CEST,M3.5.0/02,M10.5.0/03" als build_flag setzen
#ifndef LICENSE_TZ
#define LICENSE_TZ "UTC0"
#endif
static constexpr char LICENSE_TZ_VALUE[] = LICENSE_TZ;
static const char* const LICENSE_NTP_SERVERS[] = {
  "pool.ntp.org", "time.cloudflare.com", "de.pool.ntp.org"
};

// per board_build.embed_txtfiles eingebettet (nullterminiert)
extern const char pubkey_pem[] asm("_binary_src_license_pub_pem_start");

static volatile int64_t g_until = 0;   // Ablauf des letzten gültigen Tokens
static portMUX_TYPE g_untilMux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t g_prefsMutex = nullptr;
static Preferences prefs;

static int64_t currentUntil() {
  portENTER_CRITICAL(&g_untilMux);
  const int64_t value = g_until;
  portEXIT_CRITICAL(&g_untilMux);
  return value;
}

static void setUntil(int64_t value) {
  portENTER_CRITICAL(&g_untilMux);
  g_until = value;
  portEXIT_CRITICAL(&g_untilMux);
}

static void lockPrefs() {
  if (g_prefsMutex) xSemaphoreTake(g_prefsMutex, portMAX_DELAY);
}

static void unlockPrefs() {
  if (g_prefsMutex) xSemaphoreGive(g_prefsMutex);
}

// Nur das aufgelöste Ablaufdatum im NVS halten. Payload und Signatur werden
// ausschließlich beim Laden einer Lizenzdatei ausgewertet und nicht gecacht,
// damit ein "days"-Offset nicht bei jedem Start erneut angewendet wird.
static void storeUntil(int64_t until) {
  lockPrefs();
  prefs.begin("lic", false);
  prefs.putLong64("u", until);
  // Reste des alten Cache-Formats entfernen.
  prefs.remove("p");
  prefs.remove("s");
  prefs.end();
  unlockPrefs();
  setUntil(until);
}

// Prüft Signatur + Versionsbereich, liefert Ablaufzeit
static bool verifyToken(const String &payload, const String &sigB64, int64_t &until) {
  uint8_t sig[96];
  size_t sigLen = 0;
  if (mbedtls_base64_decode(sig, sizeof(sig), &sigLen,
        (const uint8_t *)sigB64.c_str(), sigB64.length()) != 0) return false;

  uint8_t hash[32];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
        (const uint8_t *)payload.c_str(), payload.length(), hash) != 0) return false;

  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  bool ok = mbedtls_pk_parse_public_key(&pk, (const uint8_t *)pubkey_pem,
                                        strlen(pubkey_pem) + 1) == 0 &&
            mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash),
                              sig, sigLen) == 0;
  mbedtls_pk_free(&pk);
  if (!ok) return false;

  int fw = 0;
  long long u = 0;
  int d = 0;
  if (sscanf(payload.c_str(), "fw=%d;until=%lld", &fw, &u) != 2) {
    if (sscanf(payload.c_str(), "fw=%d;days=%d", &fw, &d) != 2)
      return false;
    // Relativ zur aktuellen Zeit: genau einmal beim Laden der Lizenzdatei
    // in ein absolutes Datum umrechnen. Ohne Zeitsynchronisation wäre der
    // Wert unbrauchbar und dürfte nicht dauerhaft gespeichert werden.
    if (!licenseTimeSynced()) return false;
    u = time(nullptr) + static_cast<int64_t>(d) * 24 * 3600;
  }
  if (fw != LICENSE_FW_MAJOR) return false;
  until = u;
  return true;
}

// Datei: Zeile 1 = Payload, Zeile 2 = Base64-Signatur
static bool splitToken(const String &body, String &payload, String &sig) {
  int nl = body.indexOf('\n');
  if (nl < 0) return false;
  payload = body.substring(0, nl);  payload.trim();
  sig = body.substring(nl + 1);     sig.trim();
  return payload.length() && sig.length();
}

static bool fetchBody(String &body) {
  WiFiClientSecure client;
  client.setInsecure();   // Echtheit sichert die Signatur, nicht TLS (s. u.)
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(client, LICENSE_URL)) return false;
  int code = http.GET();
  if (code == 200) body = http.getString();
  http.end();
  return code == 200;
}

static void loadCache() {
  lockPrefs();
  prefs.begin("lic", true);
  const int64_t u = prefs.getLong64("u", 0);
  prefs.end();
  unlockPrefs();
  // Kein verifyToken() beim Laden: der gespeicherte Wert ist bereits das
  // absolut aufgelöste Ablaufdatum und wird nicht noch einmal berechnet.
  setUntil(u);
}

// SNTP nur einmal starten. Ein erneutes configTzTime() würde laufende
// DNS-Abfragen und das UDP-Socket verwerfen und den Sync erneut verzögern.
static void startTimeSync() {
  sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
  configTzTime(LICENSE_TZ_VALUE,
               LICENSE_NTP_SERVERS[0],
               LICENSE_NTP_SERVERS[1],
               LICENSE_NTP_SERVERS[2]);

  // Server 0 direkt per IP (Cloudflare NTP). Damit funktioniert die erste
  // Synchronisation auch dann, wenn DNS noch nicht verfügbar ist.
  const ip_addr_t ntpAddr = IPADDR4_INIT_BYTES(162, 159, 200, 123);
  esp_sntp_setserver(0, &ntpAddr);
}

static bool waitForTimeSync(uint32_t timeoutMs) {
  const uint32_t startedAt = millis();
  while (!licenseTimeSynced() && millis() - startedAt < timeoutMs) {
    vTaskDelay(pdMS_TO_TICKS(250));
  }
  return licenseTimeSynced();
}

static void licenseTask(void *) {
  bool timeSyncStarted = false;
  for (;;) {
    // Kurzer Rhythmus, bis Zeit und Lizenz wirklich verfügbar sind.
    // Nur bei erfolgreichem Sync + gültiger Lizenz auf 6 h zurückfallen.
    uint32_t delay = 60UL * 1000UL;
    if (WiFi.status() == WL_CONNECTED) {
      if (!timeSyncStarted) {
        startTimeSync();
        timeSyncStarted = true;
        waitForTimeSync(15000);
      } else if (!licenseTimeSynced()) {
        // SNTP läuft schon im Hintergrund; nur kurz warten, nicht neu starten.
        waitForTimeSync(2000);
      }

      String body, p, s;
      int64_t u;
      if (fetchBody(body) && splitToken(body, p, s) && verifyToken(p, s, u)) {
        // Nur das aufgelöste Ablaufdatum cachen. Ein abgelaufenes Token
        // überschreibt es (Sofortsperre), bis ein neues eintrifft.
        storeUntil(u);
      }
      // Solange die Lizenz gültig ist, genügt der 6-h-Rhythmus. Nach Ablauf
      // bleibt es bei 60 s, damit spätestens dann neu eingelesen wird.
      if (licenseTimeSynced() && licenseOk()) {
        delay = 6UL * 3600UL * 1000UL;
      }
    }
    // Achtung: pdMS_TO_TICKS() rechnet hier mit 32 Bit und
    // configTICK_RATE_HZ=1000 (Arduino-Vorgabe). 6 h = 21.600.000 ms wuerden
    // beim Multiplizieren mit 1000 ueberlaufen (-> nur ca. 125 s statt 6 h).
    // Deshalb die Umrechnung mit 64-Bit-Zwischenergebnis.
    const uint64_t ticks =
        (static_cast<uint64_t>(delay) * configTICK_RATE_HZ) / 1000ULL;
    vTaskDelay(static_cast<TickType_t>(ticks));
  }
}

bool licenseOk() {
  const time_t now = time(nullptr);
  const int64_t until = currentUntil();
  if (until == 0) return false;                    // nie ein gültiges Token gesehen
  if (now < 1700000000) return true;               // Zeit unbekannt -> Fail-open
  return now < until;
}

int64_t licenseUntil() {
  return currentUntil();
}

bool licenseTimeSynced() {
  return time(nullptr) >= 1700000000;
}

int64_t licenseRemainingSeconds() {
  const int64_t until = currentUntil();
  if (until == 0) return -1;
  if (!licenseTimeSynced()) return -2;
  const int64_t remaining = until - static_cast<int64_t>(time(nullptr));
  return remaining > 0 ? remaining : 0;
}

bool licenseApplyToken(const String& body) {
  String p, s;
  int64_t u;
  if (!splitToken(body, p, s) || !verifyToken(p, s, u)) return false;
  storeUntil(u);
  return true;
}

void licenseBegin() {
  g_prefsMutex = xSemaphoreCreateMutex();
  loadCache();
  xTaskCreate(licenseTask, "license", 8192, nullptr, 1, nullptr);
}
