#!/usr/bin/env python3
"""Validate the public release file set and scan its contents for local data."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


REQUIRED_FILES = {
    "bootloader.bin",
    "firmware.bin",
    "partitions.bin",
    "INSTALLATION.md",
    "INSTALLATION.en.md",
    "LICENSE",
    "LICENSES/LGPL-2.1.txt",
    "manifest.json",
    "NOTICE",
    "RELEASE-NOTES.md",
    "SHA256SUMS.txt",
}
OPTIONAL_FILES = {"current.txt"}
RELEASE_ARTIFACTS = {"bootloader.bin", "firmware.bin", "partitions.bin"}
MANIFEST_FIELDS = {
    "version",
    "gitRevision",
    "buildEnvironment",
    "board",
    "platformioCore",
    "artifacts",
}
WINDOWS_PATH = re.compile(r"(?<![A-Za-z0-9])[A-Za-z]:[\\/][^\x00-\x20<>:\"|?*]+", re.I)
WINDOWS_USER_PATH = re.compile(
    r"(?<![A-Za-z0-9])[A-Za-z]:[\\/](?:Users|Documents and Settings)[\\/][^\\/\x00-\x20<>:\"|?*]+",
    re.I,
)
UNIX_USER_PATH = re.compile(
    r"(?<![:A-Za-z0-9])/(?:home|Users|root|tmp|workspace|workspaces|private/var/folders)/[^\x00-\x20<>|]+",
    re.I,
)
PERSONAL_COM_PORT = re.compile(r"\bCOM[1-9][0-9]*\b", re.I)
PRIVATE_KEY_BLOCK = re.compile(
    r"-----BEGIN (?P<label>(?:[A-Z0-9]+ )*PRIVATE KEY)-----\r?\n"
    r"(?:[A-Za-z0-9+/=]{1,76}\r?\n){2,}"
    r"-----END (?P=label)-----",
    re.I,
)
VERSION = re.compile(r"\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?\Z")
REVISION = re.compile(r"[0-9a-f]{12}\Z")
SHA256 = re.compile(r"[0-9a-f]{64}\Z")
CHECKSUM_LINE = re.compile(r"([0-9a-f]{64})  ([^/\\]+)\Z")
RECOGNIZED_TOKENS = (
    re.compile(rb"\bAKIA[0-9A-Z]{16}\b"),
    re.compile(rb"\bgh[pousr]_[A-Za-z0-9_]{30,}\b"),
    re.compile(rb"\bgithub_pat_[A-Za-z0-9_]{30,}\b"),
    re.compile(rb"\bxox[baprs]-[A-Za-z0-9-]{20,}\b"),
)


class ReleaseValidationError(ValueError):
    pass


def _validate_manifest(contents: dict[str, bytes], project_root: Path | None) -> None:
    try:
        manifest = json.loads(contents["manifest.json"].decode("utf-8-sig"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ReleaseValidationError(f"Release manifest is not valid UTF-8 JSON: {error}") from error
    if not isinstance(manifest, dict) or set(manifest) != MANIFEST_FIELDS:
        raise ReleaseValidationError("Release manifest has missing or unapproved fields.")

    version = manifest["version"]
    revision = manifest["gitRevision"]
    if not isinstance(version, str) or not VERSION.fullmatch(version):
        raise ReleaseValidationError("Release manifest has an invalid version.")
    if not isinstance(revision, str) or not REVISION.fullmatch(revision):
        raise ReleaseValidationError("Release manifest has an invalid source revision.")
    if manifest["buildEnvironment"] != "esp32dev":
        raise ReleaseValidationError("Release manifest has an unexpected build environment.")
    if manifest["board"] != "esp32-c6-devkitc-1":
        raise ReleaseValidationError("Release manifest has an unexpected board.")
    if manifest["platformioCore"] != "6.2.0":
        raise ReleaseValidationError("Release manifest has an unexpected PlatformIO Core version.")

    artifact_hashes = manifest["artifacts"]
    if not isinstance(artifact_hashes, dict) or set(artifact_hashes) != RELEASE_ARTIFACTS:
        raise ReleaseValidationError("Release manifest has a missing or unapproved artifact hash.")
    for name in sorted(RELEASE_ARTIFACTS):
        expected_hash = artifact_hashes[name]
        if not isinstance(expected_hash, str) or not SHA256.fullmatch(expected_hash):
            raise ReleaseValidationError(f"Release manifest has an invalid SHA-256 for {name}.")
        actual_hash = hashlib.sha256(contents[name]).hexdigest()
        if expected_hash != actual_hash:
            raise ReleaseValidationError(f"Release manifest SHA-256 does not match {name}.")

    try:
        checksum_lines = contents["SHA256SUMS.txt"].decode("ascii").splitlines()
    except UnicodeDecodeError as error:
        raise ReleaseValidationError("SHA256SUMS.txt must contain ASCII checksum records.") from error
    checksums = {}
    for line in checksum_lines:
        match = CHECKSUM_LINE.fullmatch(line)
        if not match or match.group(2) in checksums:
            raise ReleaseValidationError("SHA256SUMS.txt has an invalid or duplicate checksum record.")
        checksums[match.group(2)] = match.group(1)
    if checksums != artifact_hashes:
        raise ReleaseValidationError("SHA256SUMS.txt does not match manifest artifact hashes.")

    notes = contents["RELEASE-NOTES.md"].decode("utf-8-sig", errors="replace").strip()
    if not notes or not notes.startswith(f"# Release notes for v{version}"):
        raise ReleaseValidationError("Release notes are missing or do not match the manifest version.")

    if project_root is not None:
        version_file = project_root / "VERSION"
        if version_file.is_file() and version_file.read_text(encoding="ascii").strip() != version:
            raise ReleaseValidationError("Release manifest version does not match VERSION.")
        try:
            result = subprocess.run(
                ["git", "-C", str(project_root), "rev-parse", "--short=12", "HEAD"],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
        except (OSError, subprocess.CalledProcessError) as error:
            raise ReleaseValidationError(f"Unable to verify release source revision: {error}") from error
        if result.stdout.strip() != revision:
            raise ReleaseValidationError("Release manifest revision does not match the source checkout.")


def _text_views(data: bytes) -> tuple[str, str]:
    return data.decode("latin-1"), data.decode("utf-16le", errors="ignore")


def _known_local_paths(project_root: Path | None) -> set[str]:
    candidates = []
    if project_root is not None:
        candidates.append(project_root)
    for variable in ("USERPROFILE", "HOME"):
        value = os.environ.get(variable)
        if value:
            candidates.append(Path(value))

    paths = set()
    for candidate in candidates:
        try:
            rendered = str(candidate.resolve())
        except OSError:
            rendered = str(candidate)
        for variant in (rendered, rendered.replace("\\", "/"), rendered.replace("/", "\\")):
            normalized = variant.rstrip("\\/")
            if normalized:
                paths.add(normalized.casefold())
    return paths


def scan_content(data: bytes, project_root: Path | None = None) -> list[str]:
    findings = []
    known_paths = _known_local_paths(project_root)
    for text in _text_views(data):
        folded = text.casefold()
        if any(path in folded for path in known_paths):
            findings.append("known local user or project path")
            break
        if WINDOWS_USER_PATH.search(text):
            findings.append("Windows user-profile path")
            break
        if UNIX_USER_PATH.search(text):
            findings.append("Unix user or temporary build path")
            break
        if WINDOWS_PATH.search(text):
            findings.append("Windows absolute path")
            break
        if PERSONAL_COM_PORT.search(text):
            findings.append("numbered COM port")
            break
        if PRIVATE_KEY_BLOCK.search(text):
            findings.append("private-key PEM block")
            break
    if any(pattern.search(data) for pattern in RECOGNIZED_TOKENS):
        findings.append("recognized credential token")
    return findings


def _release_files(release_dir: Path, require_current: bool) -> list[tuple[str, Path]]:
    if not release_dir.is_dir():
        raise ReleaseValidationError(f"Release directory does not exist: {release_dir}")

    actual: set[str] = set()
    files = []
    for path in release_dir.rglob("*"):
        relative = path.relative_to(release_dir).as_posix()
        if path.is_symlink():
            raise ReleaseValidationError(f"Release contains a symbolic link: {relative}")
        if path.is_dir():
            if relative != "LICENSES":
                raise ReleaseValidationError(f"Release contains an unapproved directory: {relative}")
            continue
        if not path.is_file():
            raise ReleaseValidationError(f"Release contains a non-file entry: {relative}")
        actual.add(relative)
        files.append((relative, path))

    missing = REQUIRED_FILES - actual
    if missing:
        raise ReleaseValidationError(f"Release is missing required files: {', '.join(sorted(missing))}")
    if require_current and "current.txt" not in actual:
        raise ReleaseValidationError("Signed release metadata current.txt is required.")

    unexpected = actual - REQUIRED_FILES - OPTIONAL_FILES
    if unexpected:
        raise ReleaseValidationError(f"Release contains unapproved files: {', '.join(sorted(unexpected))}")
    return sorted(files)


def validate_release_directory(
    release_dir: Path, project_root: Path | None = None, require_current: bool = False
) -> list[tuple[str, Path]]:
    files = _release_files(release_dir, require_current)
    failures = []
    contents = {}
    for relative, path in files:
        try:
            data = path.read_bytes()
        except OSError as error:
            raise ReleaseValidationError(f"Unable to read release file {relative}: {error}") from error
        contents[relative] = data
        findings = scan_content(data, project_root)
        failures.extend(f"{relative}: {finding}" for finding in findings)
    if failures:
        raise ReleaseValidationError("Local or sensitive data found:\n  " + "\n  ".join(failures))
    _validate_manifest(contents, project_root)
    return files


def create_release_archive(
    release_dir: Path,
    archive_path: Path,
    project_root: Path | None = None,
    require_current: bool = False,
) -> None:
    files = validate_release_directory(release_dir, project_root, require_current)
    if archive_path.exists():
        raise ReleaseValidationError(f"Release archive already exists: {archive_path}")
    archive_path.parent.mkdir(parents=True, exist_ok=True)

    temporary_path = None
    try:
        with tempfile.NamedTemporaryFile(
            prefix=f".{archive_path.name}.", suffix=".tmp", dir=archive_path.parent, delete=False
        ) as temporary:
            temporary_path = Path(temporary.name)
        with ZipFile(temporary_path, "w", compression=ZIP_DEFLATED) as archive:
            for relative, path in files:
                archive.write(path, relative)
        validate_release_archive(temporary_path, project_root, require_current)
        temporary_path.replace(archive_path)
    except Exception:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)
        raise


def validate_release_archive(
    archive_path: Path, project_root: Path | None = None, require_current: bool = False
) -> None:
    expected = REQUIRED_FILES | ({"current.txt"} if require_current else set())
    try:
        with ZipFile(archive_path) as archive:
            names = archive.namelist()
            actual = set(names)
            if len(names) != len(actual):
                raise ReleaseValidationError("Release archive contains duplicate file entries.")
            if actual - REQUIRED_FILES - OPTIONAL_FILES:
                raise ReleaseValidationError(
                    "Release archive contains unapproved files: "
                    + ", ".join(sorted(actual - REQUIRED_FILES - OPTIONAL_FILES))
                )
            if not expected <= actual:
                raise ReleaseValidationError(
                    "Release archive is missing required files: " + ", ".join(sorted(expected - actual))
                )
            if require_current and "current.txt" not in actual:
                raise ReleaseValidationError("Signed release metadata current.txt is required.")
            contents = {}
            for name in sorted(actual):
                data = archive.read(name)
                contents[name] = data
                findings = scan_content(data, project_root)
                if findings:
                    raise ReleaseValidationError(
                        f"Local or sensitive data found in archive {name}: {', '.join(findings)}"
                    )
            _validate_manifest(contents, project_root)
    except OSError as error:
        raise ReleaseValidationError(f"Unable to read release archive {archive_path}: {error}") from error


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release-dir", type=Path, required=True)
    parser.add_argument("--project-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--archive-path", type=Path)
    parser.add_argument("--require-current", action="store_true")
    args = parser.parse_args()

    try:
        if args.archive_path:
            create_release_archive(
                args.release_dir, args.archive_path, args.project_root, args.require_current
            )
            print(f"Release directory and archive passed hygiene checks: {args.archive_path}")
        else:
            validate_release_directory(args.release_dir, args.project_root, args.require_current)
            print(f"Release directory passed hygiene checks: {args.release_dir}")
    except (OSError, ReleaseValidationError) as error:
        print(f"Release artifact validation failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
