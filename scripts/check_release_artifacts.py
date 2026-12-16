#!/usr/bin/env python3
"""Validate the public release file set and scan its contents for local data."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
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
    "SHA256SUMS.txt",
}
OPTIONAL_FILES = {"current.txt"}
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
    r"-----BEGIN (?P<label>(?:RSA |EC |DSA |ENCRYPTED )?PRIVATE KEY)-----\r?\n"
    r"(?:[A-Za-z0-9+/=]{1,76}\r?\n){2,}"
    r"-----END (?P=label)-----",
    re.I,
)


class ReleaseValidationError(ValueError):
    pass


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
    for relative, path in files:
        try:
            findings = scan_content(path.read_bytes(), project_root)
        except OSError as error:
            raise ReleaseValidationError(f"Unable to read release file {relative}: {error}") from error
        failures.extend(f"{relative}: {finding}" for finding in findings)
    if failures:
        raise ReleaseValidationError("Local or sensitive data found:\n  " + "\n  ".join(failures))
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
            for name in sorted(actual):
                findings = scan_content(archive.read(name), project_root)
                if findings:
                    raise ReleaseValidationError(
                        f"Local or sensitive data found in archive {name}: {', '.join(findings)}"
                    )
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
