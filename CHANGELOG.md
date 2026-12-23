# Changelog

Notable changes are recorded here.

## 2.1.1

- Show recognized Gen1, Gen2, Gen3, and Gen4 hardware generations in the Wi-Fi
  device list and generation filter. Devices without a recognized Shelly
  generation value remain in the Gen2+ compatibility family and are labeled
  as unknown.
- Show per-device firmware update phases from the persisted update jobs in
  the device list and update history. Failures, verification retries,
  completion, cancellation, and update-history persistence problems remain
  visible without presenting an unverified percentage.
- After confirming the installed target firmware version, refresh firmware
  availability so newer stable or beta releases remain visible. A failed
  follow-up check no longer turns a confirmed installation into a failed
  update job.
- Show firmware updates as source-to-target version changes in device and
  central update history. Existing update-history entries remain readable and
  display an unknown source version rather than an invented one.
- Show backup capability for selected devices in single- and bulk-update
  confirmations. No configuration backup is created automatically; unknown
  capabilities remain clearly marked without preventing an update.
- Add a responsive Wi-Fi action legend and fixed action slots so device
  details stay at the right edge whether or not firmware updates are
  available.
- Hide the per-device update status message after one day; update history
  remains available in the device details and central history.

## 2.1.0

- Show a persistent, animated backup status while the Shelly prepares the
  archive and display received bytes while the browser streams the download.
- Let users create encrypted configuration backups. Show the Shelly-generated
  decryption key after a successful download without persisting it in backup
  history; unencrypted backups remain available as an explicit choice.
- Accept direct `Sys.DownloadBackup` chunk payloads as well as JSON-RPC
  `result`-wrapped payloads, and log bounded, redacted transfer diagnostics.
- Wait for the post-reboot `Sys.GetStatus.backup` metadata before requesting
  backup chunks, since the archive is generated during device startup.
- Name configuration backup ZIP downloads from the device label and model,
  allow an optional user-edited filename, and persist the safe normalized name
  with each backup history job.
- Show the ZIP filename in configuration backup history and remove manager
  uptime details from the history display.
- Add an authenticated, same-origin restore endpoint that streams bounded ZIP
  chunks to a selected Gen2+ device using the documented `Sys.UploadBackup`
  and `Sys.RestoreBackup` RPCs. The server requires matching model,
  application, and firmware metadata from the device manifest and an explicit
  restore confirmation. Firmware updates, backups, and OTA remain locked for
  up to two minutes after the restore request while the device reboots.
  Hardware verification is still required.
- Add a restore form to Configuration Backups with a local ZIP picker, a live
  restore-interface check for the selected target, upload progress, and cancel
  handling. The UI warns about configuration replacement, restart, possible
  disconnection, the 1 MiB limit, and the still-pending hardware verification.
- Keep backup capability errors visible in a dismissible viewport alert, even
  when the dashboard status line is off screen.

## 2.0.0

- Add pinned CI for native Unity tests, ESP32 builds, repository secret
  hygiene, and unsigned release dry runs. Release checks now verify manifest
  revisions and hashes, checksum files, and version-matched release notes.
- Package releases as an explicitly allowlisted ZIP and scan every released
  file for local absolute paths, user/build directories, numbered COM ports,
  and private-key material before publishing. Release metadata retains the
  version, revision, build environment, PlatformIO Core version, and SHA-256 values;
  byte-for-byte reproducibility across build paths is not yet demonstrated.
- Remove periodic manager self-update checks and move manager release
  metadata and firmware to signed GitHub releases, not spottracker.de.
  Shelly firmware checks remain daily and user-triggered; automatic checks
  keep update-source connectivity failures from appearing as device errors.
  Local device management and discovery do not need an Internet connection.
  The firmware sends no telemetry; see `docs/network-and-privacy.md`.
- Remove firmware license retrieval, token/signature checks, expiry handling,
  license upload, status fields, and license-based feature restrictions.
  Device actions remain protected by authentication, same-origin checks,
  store readiness, input validation, and operation busy checks. Core
  functionality no longer depends on synchronized time. Existing license data
  in NVS is left untouched and ignored.
- Keep manager self-update signatures independent from licensing by naming
  the embedded verification key `update_metadata_pub.pem` and the private
  release signing key `update_metadata_priv.pem`.

## 1.6.1

- Fix manager web authentication for concurrent browser sessions. The
  previous Digest challenge stored one nonce and opaque value globally in the
  Arduino `WebServer`, so opening the UI in another device could invalidate
  the first device's current authentication. The UI now uses stateless HTTP
  Basic authentication and supports independent login sessions.
- After a successful manual firmware upload, automatically open the dashboard
  once the manager restarts instead of remaining on the upload page.
- Replace Wi-Fi and BLE device action text buttons with compact icon buttons
  and descriptive tooltips to prevent them from wrapping.
- Add a Shelly Firmware Manager logo to the dashboard header, aligned with the
  content below.

## 1.6.0

- Add an automatic manager self-update check: with a valid license and WiFi
  the manager fetches the signed metadata file
  `https://spottracker.de/downloads/current.txt` every 6 hours (first check
  5 minutes after boot), verifies its ECDSA-P-256/SHA-256 signature, and
  compares versions. A newer release is shown as a badge on the
  "Firmware Update" nav link and an update card with release page, SHA-256,
  and size. The confirmed "Update installieren" CTA makes the manager
  download the binary itself, verify the SHA-256 while streaming, and flash
  only after successful verification. No installation without an explicit
  confirmed click; no downgrades or pre-releases. Manual file upload under
  `/update` remains the fallback. Self-update is blocked while device
  updates, backups, or manual OTA uploads are active.
- Add `POST /api/firmware/check` and `POST /api/firmware/update` plus new
  `/api/status` fields for check and install state, progress, and errors.
- Sign update metadata in the release process: `scripts/release.ps1` now
  calls the new `scripts/sign_update_metadata.ps1` to create a signed
  `current.txt` in every release directory. Releases require the gitignored
  `license_priv.pem` and fail without it; `-SkipUpdateMetadata` exists only
  for local dry runs and warns in the log. `scripts/check_site_i18n.py`
  additionally validates that `site/downloads/current.txt` matches the
  highest published release manifest.
- Harden the manager self-update path (step 7): the installer now applies the
  same stable-only/no-downgrade policy as the dashboard check, rejects
  bodies with bytes beyond the signed size, and documents the boundary and
  soak-test protocol in `docs/firmware-self-update-acceptance.md`. The
  dashboard shows the last self-update check time and state. Decisions: keep
  the shared ECDSA signing key (no separate update key) and keep
  `setInsecure()` (no TLS/CA hardening); authenticity remains signature plus
  SHA-256. Hardware acceptance is still pending, so there is no release
  sign-off yet.
- Fix the license refresh interval: a 32-bit overflow in `pdMS_TO_TICKS()`
  shortened the intended 6-hour delay to about 2 minutes. The tick conversion
  now uses 64-bit intermediate arithmetic.

- Fix a `loopTask` stack overflow (Guru Meditation: stack protection fault)
  during `/config/import`. The three import branches are now separate
  non-inlined functions, and the ~15 KiB BLE inventory snapshot is allocated
  on the heap instead of the stack.
- Fix `/config/import` hanging after a failed or cancelled browser upload.
  Stale upload state no longer blocks the next request, and authentication is
  checked in the final handler instead of in the middle of the multipart body.
- Enlarge both OTA app slots from 0x1C0000 to 0x1E0000 (1.75 to 1.875 MiB)
  and shrink LittleFS from 0x70000 to 0x30000 (448 to 192 KiB) in
  `ota_4mb.csv`. Existing devices need a full flash with the new
  `partitions.bin`; export configuration, devices and BLE inventory first.
  The update history cannot be exported and is lost when the data partition
  moves from `0x390000` to `0x3D0000`.
- Block all device actions and background scans when the license is invalid.
  WiFi/BLE removal stays available; discovery, BLE scans, background scans,
  firmware checks/updates, and backup actions are rejected by the server and
  disabled in the web UI.
- Add an English version of the project and download pages under `/en/`,
  including reciprocal hreflang metadata, bilingual sitemap and llms files,
  and shared assets.
- Ship bilingual installation guides (`INSTALLATION.md`,
  `INSTALLATION.en.md`) with future releases.
- Remove the `/downloads/latest/` alias and its duplicated binaries; all
  download links now point directly to the versioned release directory
  (`/downloads/v<version>/`).

## 1.5.0

- Add an automatic daily firmware check for all managed WLAN devices. It runs
  independently of manual checks, starts 60 seconds after boot and repeats
  every 24 hours of uptime, pausing while WiFi is unavailable or an update or
  backup is active.
- Add bulk firmware updates: select multiple eligible WLAN devices in the
  web UI and queue them for the chosen Stable/Beta channel in one confirmed
  `POST /api/update/bulk` request. The batch is persisted atomically, and
  ineligible devices are skipped with per-device reasons.
- Raise the update-history limit to the maximum managed device count (50)
  and enlarge the persisted update store accordingly.
- Add device-list backup eligibility so the Backup action can be disabled
  before any device access, with per-device reasons. The detailed live
  capability check still runs when a backup starts.
- Add manual configuration backups for supported WLAN devices. The web UI
  creates a backup job, streams the Shelly ZIP archive directly to the
  browser, and keeps persistent metadata (device, model, generation,
  firmware, trigger, state, size, SHA-256, and export status). Archive
  contents are not stored on the manager, so a new backup is required for
  another export. Automatic backups before firmware updates remain future
  work.
- Add a fail-closed backup capability check. Gen1 devices and documented
  model exclusions are reported as unsupported; unvalidated Gen2+ models,
  missing authentication, and unreachable devices are reported as unknown
  or unavailable. Active firmware updates and backups block each other.
- Add `GET /api/backups/capability`, `GET /api/backups/jobs`,
  `POST /api/backups`, `POST /api/backups/download`,
  `POST /api/backups/cancel`, and `POST /api/backups/delete`. All routes
  require manager authentication; mutating routes also enforce same-origin.
- Limit backup archives to 1 MiB and transfers to 10 minutes, calculate
  SHA-256 while streaming, and mark an export successful only after the
  complete stream and a valid digest.
- Add host unit tests for the backup model, transport, and metadata codec.
- Document backup compatibility findings, the implementation plan, and the
  project roadmap; link the firmware archive in the README.
- Add a public download site for firmware 1.3.2 with installation guide,
  checksums, sitemap/robots metadata, structured data, favicon, and an
  IONOS Deploy Now workflow.

## 1.3.2

- Load the web UI data endpoints sequentially instead of with `Promise.all`
  to make the root page more robust.
- Let device lists pass scrolling to the page at the top and bottom edges.
- Decode BTHome button events and show them in the BLE device details.
- Add BLE device filtering and support additional BTHome object types.
- Add progress-aware refresh and duplicate-action guards for firmware checks
  in the web UI.
- Raise the maximum number of BLE devices to 50 and improve header
  navigation.
- Add an API and UI action to reset the update history; reset is refused
  while updates are queued or running.
- Split WLAN and BLE devices into collapsible panels with sticky table
  headers and streamlined filters.
- Recover the BLE scan state when the completion callback is missed and
  link device IP addresses in the WLAN list.
- Add busy and progress feedback for device actions, mark active update
  jobs, and refresh faster while work is in progress.
- Add active update detection and improve device state reporting.
- Enhance BLE background scanning and decode additional BTHome objects.
- Add OTA firmware upload through the authenticated web UI.
- Persist configuration in LittleFS, remove embedded credentials, use a
  fixed setup access point, and support optional static IP configuration.
- Add BLE inventory codec and persistence.
- Add bulk firmware checks for WLAN devices, device removal for WLAN and
  BLE devices, WiFi details, and BLE details in the web UI.
- Fix the `serviceUuids` type check to use `JsonArrayConst`.

## 0.1.0

- Initial versioned ESP32-C6 firmware release workflow.
- Show firmware version, Git revision, and PlatformIO build environment in
  the authenticated system-status API and web interface.
- Package bootloader, partition table, and firmware with a JSON manifest
  and SHA-256 checksums from a clean checkout.
- Document installation, recovery, configuration backup/restore, and
  generation/model support boundaries.
- No direct BLU firmware OTA; consult the release documentation and
  Session 8 decision for supported official update paths.
