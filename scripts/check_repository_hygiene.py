#!/usr/bin/env python3
"""Fail if repository files contain private keys, common tokens, or secret files."""

from __future__ import annotations

from pathlib import PurePosixPath
import re
import subprocess
import sys


FORBIDDEN_PATHS = (
    re.compile(r"(^|/)include/secrets[^/]*\.h$", re.I),
    re.compile(r"(^|/)[^/]*_(?:priv|private)[^/]*\.pem$", re.I),
    re.compile(r"(^|/)\.env(?:\..*)?$", re.I),
    re.compile(r"(^|/)(?:credentials|secrets)\.[^/]+$", re.I),
)
PRIVATE_KEY = re.compile(
    rb"-----BEGIN ((?:[A-Z0-9]+ )*PRIVATE KEY)-----[\r\n]"
    rb"(?:[A-Za-z0-9+/=]{1,100}[\r\n]){2,}"
    rb"-----END \1-----",
    re.I,
)
TOKEN_PATTERNS = (
    re.compile(rb"\bAKIA[0-9A-Z]{16}\b"),
    re.compile(rb"\bgh[pousr]_[A-Za-z0-9_]{30,}\b"),
    re.compile(rb"\bgithub_pat_[A-Za-z0-9_]{30,}\b"),
    re.compile(rb"\bxox[baprs]-[A-Za-z0-9-]{20,}\b"),
)


def scan_path(path: str, content: bytes) -> list[str]:
    findings = []
    normalized = PurePosixPath(path).as_posix()
    if any(pattern.search(normalized) for pattern in FORBIDDEN_PATHS):
        findings.append("forbidden secret-file path")
    if PRIVATE_KEY.search(content):
        findings.append("private-key PEM block")
    if any(pattern.search(content) for pattern in TOKEN_PATTERNS):
        findings.append("recognized credential token")
    return findings


def repository_files() -> list[str]:
    result = subprocess.run(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    return [path.decode("utf-8", errors="surrogateescape") for path in result.stdout.split(b"\0") if path]


def main() -> int:
    failures = []
    try:
        paths = repository_files()
    except (OSError, subprocess.CalledProcessError) as error:
        print(f"Repository hygiene scan could not list tracked files: {error}", file=sys.stderr)
        return 2

    for path in paths:
        try:
            with open(path, "rb") as source:
                findings = scan_path(path, source.read())
        except OSError as error:
            print(f"Repository hygiene scan could not read {path}: {error}", file=sys.stderr)
            return 2
        failures.extend(f"{path}: {finding}" for finding in findings)

    if failures:
        print("Repository hygiene scan failed:\n  " + "\n  ".join(failures), file=sys.stderr)
        return 1
    print(f"Repository hygiene scan passed ({len(paths)} repository files).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
