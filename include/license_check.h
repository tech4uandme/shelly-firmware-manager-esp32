#pragma once
#include <Arduino.h>

void licenseBegin();   // einmal in setup() aufrufen, nach WiFi.begin()
bool licenseOk();      // billig, überall abfragbar

// Ablaufzeit des letzten gültigen Tokens (Unix-Sekunden, 0 = keines)
int64_t licenseUntil();

// -1 = kein Token, -2 = Systemzeit nicht synchron, sonst verbleibende Sekunden
int64_t licenseRemainingSeconds();
bool licenseTimeSynced();

// Prüft Signatur + Versionsbereich einer hochgeladenen Lizenzdatei und speichert
// nur das daraus berechnete Ablaufdatum (keine Payload, keine Signatur).
// Format: Zeile 1 = Payload, Zeile 2 = Base64-Signatur.
bool licenseApplyToken(const String& body);
