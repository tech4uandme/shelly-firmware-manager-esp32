# Shelly Firmware Manager (ESP32-C6)

[🇩🇪 Deutsche README](README.md) · **🇬🇧 English**

Local firmware manager for **Shelly Gen1–Gen4** devices that runs directly
on an **ESP32-C6**.

> [!TIP]
> ## Install in 2 minutes – no toolchain needed
>
> Plug in an **ESP32-C6** (4 MB flash) via USB and flash it straight from your browser (Chrome, Edge or Opera):
>
> **[→ Install in browser](https://spottracker.de/en/flash/)** · [Deutsch](https://spottracker.de/flash/)
>
> Prefer the command line or need the raw files? See [Downloads](https://spottracker.de/en/downloads/).

## Demo video

[![Shelly Firmware Manager – demo video](https://img.youtube.com/vi/atK_X6UzMUQ/maxresdefault.jpg)](https://www.youtube.com/watch?v=atK_X6UzMUQ)

---

🌐 Website: [spottracker.de](https://www.spottracker.de) · 📥 [Downloads](https://spottracker.de/downloads) · 💡 [Feature-Board](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3)

Opening these links contacts those services from your browser; the firmware
does not depend on them at runtime.

## The problem

If you run many Shelly devices, you usually check firmware versions one device
at a time, in the app or in each device's web UI. That is tedious and hard to
keep track of. Setting up a separate server (Docker, Raspberry Pi, PC) is
overkill for many home networks.

## The solution

The Shelly Firmware Manager runs as firmware on a small ESP32-C6 board. It
discovers Shelly devices on your local Wi-Fi and shows firmware versions and
available updates in its own web interface, from which you can start updates.

## Features

- Automatic discovery of Wi-Fi Shellys on the local network
- Installed and available firmware versions and update status per device
- Start updates directly from the web interface
- Wi-Fi and BLE inventory, including a BTHome filter
- Device management, including manual device entry and per-device details
- Update history with device, target version, and result
- Built-in web interface served by the ESP32

## Requirements and Internet access

| What | Details |
|---|---|
| Hardware | ESP32-C6 with 4 MB flash (developed and tested); other compatible ESP32 boards are not guaranteed |
| Network | Local Wi-Fi; browser on the same network |
| Shelly | Gen1 to Gen4 |
| Internet | Not needed for local management, discovery, or stored inventories. Needed for a manager self-update check only after the user requests it; a Shelly may need access to its own firmware source. |

The firmware has no license-server or project-operated service dependency.
It contacts GitHub only for a user-requested manager update check/install.
Shelly checks are made to Shellys on the local network; any Internet access
used by a Shelly to fetch its own firmware depends on that device and its
firmware. No telemetry is sent. Exact data flows and limitations, including
unencrypted HTTP, are described in the
[network and data-flow overview](docs/network-and-privacy.md).

The source is licensed at no charge under Apache-2.0. Hardware, Internet
access, or optional third-party services may still involve costs.

## Build from source

Python 3 on `PATH` is required. Install PlatformIO Core 6.2.0 and run these
commands from the repository root:

```powershell
python -m pip install platformio==6.2.0
python -m platformio run -e esp32dev
```

Native tests can be run with:

```powershell
python -m platformio test -e native
```

To upload, specify the local port explicitly, for example
`python -m platformio run -e esp32dev -t upload --upload-port COMx` (replace
`COMx` with your board's port). A normal build does not require Wi-Fi
credentials or a private signing key. The release script needs
`update_metadata_priv.pem` only to sign manager update metadata; never add
that key to the repository. `-SkipUpdateMetadata` is for local dry runs only
and does not produce a publishable release.
The release allowlist is `bootloader.bin`, `partitions.bin`, `firmware.bin`,
`INSTALLATION.md`, `INSTALLATION.en.md`, `LICENSE`, `NOTICE`,
`LICENSES/LGPL-2.1.txt`, `manifest.json`, and `SHA256SUMS.txt`; signed
releases also contain `current.txt`. Before packaging, every file and the ZIP
are checked for local absolute paths, user/build directories, numbered COM
ports, and private keys. Debug ELFs, map files, `compile_commands.json`, and
`.pio` build files are not allowed. The scan checks for these leaks, but
byte-for-byte reproducibility from different build paths has not yet been
demonstrated. Run the release checks with
`python -m unittest discover -s scripts\\tests -v`.

## Installation

> **Security before installation:** The web interface and OTA use
> unencrypted HTTP. The setup access point has the public default password
> `12345678`. Immediately set a long, unique manager password; use the device
> only on a trusted Wi-Fi network that is not reachable from the Internet;
> and treat backup downloads as secrets. See the
> [data and security overview](docs/network-and-privacy.md) and
> [vulnerability reporting](SECURITY.md).

1. Download an archive from [GitHub Releases](../../releases) or the optional
   [project download page](https://spottracker.de/en/downloads).
2. Unzip it.
3. Follow the **`INSTALLATION.en.md`** guide included in the release archive.
4. Power the ESP32 via USB, connect it to Wi-Fi, and open the web interface.
5. Discover your Shellys and check their firmware versions.

On an unconfigured device, the `FirmwareManager` setup access point uses the
hard-coded, public default password `12345678`. The SSID and IP address are
printed to the serial console, but the password is not logged.

Need help flashing or setting up? Contact
[support@spottracker.de](mailto:support@spottracker.de). This is a support
contact, not a runtime service required by the device. Please report security
issues confidentially as described in [SECURITY.md](SECURITY.md).

## Maintainer, support, and contributions

The current maintainer is Björn Reichel. The project is maintainer-led: the
maintainer decides whether to accept contributions and when and whether to
make releases. There is no fixed release schedule, guaranteed response time
for general questions, independent governance, or independent release
approval. Published changes are recorded in the changelog; release artifacts
are prepared by the maintainer. Issues and pull requests provide a public
record of proposals and decisions.

Please open a [GitHub issue](../../issues) for a bug report or proposal and
use a [pull request](../../pulls) for a change. Do not put security
vulnerabilities in public issues; use the private process in
[SECURITY.md](SECURITY.md). Build, test, licensing, review, and AI disclosure
expectations are in [CONTRIBUTING.md](CONTRIBUTING.md).

## License and older releases

The source in this repository is licensed under the Apache License 2.0;
see [LICENSE](LICENSE). Third-party components retain their own licenses and
notices; see [NOTICE](NOTICE).

This license change does not apply retroactively to previously distributed
firmware binaries. Older downloads remain subject to the terms that
accompanied each release. The previous EULA explicitly names versions 1.3.2,
1.5.0, and 1.6.x and is kept separately in
[LICENSE-LEGACY-EULA.md](LICENSE-LEGACY-EULA.md) for historical reference.
It is not the license for the current source and no terms for other versions
are inferred from it.

## AI assistance

This update to the community documentation was prepared with assistance from
GitHub Copilot (Copilot SDK in VS Code) to inspect project documentation and
draft text. The available Git history does not fully record which AI tools
were used, or to what extent, for earlier development; no reliable claim
about that history can be made. The maintainer remains responsible for
review, decisions, and released changes. Future contributions involving
substantial AI assistance should disclose it in the pull request as described
in [CONTRIBUTING.md](CONTRIBUTING.md).

## Disclaimer

Shelly is a trademark of its respective owner. This independently
maintainer-led project is not official Shelly software. Firmware updates can
fail if interrupted (e.g. power loss). There is no security or hardware
certification and no guarantee of support or recovery.

---

> **Project status:** The source in this repository is licensed under
> Apache-2.0. The device has no license, account, or project-server
> runtime dependency and sends no telemetry. 
> 
> Local management, discovery,
> and stored inventories work on the LAN without Internet. Manager self-update
> checks run only after a user action and use signed GitHub release metadata.
> 
> Shelly firmware checks run daily and on demand, contacting Shellys on the
> local network; the Shelly itself may need Internet access to obtain firmware.
> See the [network and data-flow overview](docs/network-and-privacy.md) for
> triggers, destinations, and data.
>
> This repository currently has one maintainer. Contributions are welcome,
> but there is no independent or neutral governance and no claim of a large
> existing community. See [CONTRIBUTING.md](CONTRIBUTING.md) for the process.
