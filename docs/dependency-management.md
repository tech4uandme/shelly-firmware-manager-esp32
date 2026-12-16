# Dependency management and firmware build inventory

This inventory records the declared build inputs. PlatformIO resolves
additional platform packages and framework components; it is not a complete
component-by-component SBOM for the final firmware image.

## Pinned inputs

| Input | Version / source | Scope |
|---|---|---|
| Python | 3.12.8 | CI interpreter |
| PlatformIO Core | 6.2.0 (`requirements-build.txt`) | Build and test runner |
| pioarduino Espressif32 platform | 54.03.20 [release archive](https://github.com/pioarduino/platform-espressif32/releases/download/54.03.20/platform-espressif32.zip) | ESP32 platform and package metadata |
| ESP32-C6 Arduino framework | 3.2.0, resolved by the pinned platform | Firmware |
| ESP-IDF | 5.4.1, resolved by the pinned platform | Firmware framework |
| ArduinoJson | 7.4.3 ([upstream](https://github.com/bblanchon/ArduinoJson)) | Firmware library |
| NimBLE-Arduino | 2.5.2 ([upstream](https://github.com/h2zero/NimBLE-Arduino)) | Firmware library |
| Native PlatformIO platform | 1.2.1 | Hardware-independent tests |
| Unity | 2.6.1 | Native tests |
| esptool | 4.8.9 | User installation instructions; not a firmware build dependency |

Direct firmware library licenses and bundled components are listed in
[`NOTICE`](../NOTICE). Prebuilt ESP-IDF and Arduino framework components have
not been inventoried license-by-license. Do not treat this list as a complete
SBOM or a release authorization for binary redistribution.

## Upgrade and verification process

1. Review upstream release notes and security advisories before changing a
   version. Keep PlatformIO Core, native platform, Unity, the Espressif
   platform URL, and direct library versions explicit and pinned.
2. Update the dependency inventory and any affected license notices together
   with the version change. Recheck transitive framework packages resolved by
   PlatformIO; record any version or licensing differences.
3. Run the exact clean-checkout commands in `CONTRIBUTING.md`. CI additionally
   scans tracked files, runs native tests, builds the firmware, and validates
   the release package, source revision, release notes, and artifact hashes.
4. Review dependency-update proposals and CI results before merging. Dependabot
   checks the Python requirement and GitHub Actions references monthly; it
   does not automatically upgrade PlatformIO-managed firmware packages.

The CI job has read-only repository permissions, does not reference GitHub
secrets, and never creates a signed or publishable release. Signed update
metadata remains a separate maintainer-controlled local operation; private
signing keys must not be added as CI secrets or artifacts.
