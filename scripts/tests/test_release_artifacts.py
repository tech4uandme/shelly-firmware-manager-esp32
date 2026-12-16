import contextlib
import hashlib
import io
import json
from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import Mock, patch
from zipfile import ZipFile

from scripts.check_release_artifacts import (
    REQUIRED_FILES,
    ReleaseValidationError,
    create_release_archive,
    scan_content,
    validate_release_archive,
    validate_release_directory,
)


class ReleaseArtifactTests(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary_directory.name)
        self.release_dir = self.root / "release"
        self.release_dir.mkdir()
        for name in REQUIRED_FILES:
            path = self.release_dir / name
            path.parent.mkdir(parents=True, exist_ok=True)
            if name in {"bootloader.bin", "firmware.bin", "partitions.bin"}:
                path.write_bytes(b"approved release content")
            elif name == "RELEASE-NOTES.md":
                path.write_text("# Release notes for v1.2.3\n\nFixes and changes.\n")
            elif name not in {"manifest.json", "SHA256SUMS.txt"}:
                path.write_bytes(b"approved release content")

        artifact_hashes = {
            name: hashlib.sha256((self.release_dir / name).read_bytes()).hexdigest()
            for name in ("bootloader.bin", "firmware.bin", "partitions.bin")
        }
        manifest = {
            "version": "1.2.3",
            "gitRevision": "0123456789ab",
            "buildEnvironment": "esp32dev",
            "board": "esp32-c6-devkitc-1",
            "platformioCore": "6.2.0",
            "artifacts": artifact_hashes,
        }
        (self.release_dir / "manifest.json").write_text(json.dumps(manifest))
        (self.release_dir / "SHA256SUMS.txt").write_text(
            "".join(f"{digest}  {name}\n" for name, digest in artifact_hashes.items())
        )

    def tearDown(self):
        self.temporary_directory.cleanup()

    def test_valid_release_can_be_archived_and_revalidated(self):
        archive_path = self.root / "firmware.zip"
        create_release_archive(self.release_dir, archive_path)
        validate_release_directory(self.release_dir)
        validate_release_archive(archive_path)
        with ZipFile(archive_path) as archive:
            self.assertEqual(set(archive.namelist()), REQUIRED_FILES)

    def test_current_metadata_is_required_only_for_signed_release(self):
        with self.assertRaisesRegex(ReleaseValidationError, "current.txt"):
            validate_release_directory(self.release_dir, require_current=True)
        (self.release_dir / "current.txt").write_text("signed metadata")
        validate_release_directory(self.release_dir, require_current=True)

    def test_unapproved_files_are_rejected(self):
        (self.release_dir / "firmware.elf").write_bytes(b"debug image")
        with self.assertRaisesRegex(ReleaseValidationError, "firmware.elf"):
            validate_release_directory(self.release_dir)

    def test_artifact_hashes_must_match_manifest_and_checksum_file(self):
        with (self.release_dir / "firmware.bin").open("ab") as firmware:
            firmware.write(b"changed")
        with self.assertRaisesRegex(ReleaseValidationError, "SHA-256 does not match firmware.bin"):
            validate_release_directory(self.release_dir)

    def test_checksum_file_must_match_manifest(self):
        checksum_file = self.release_dir / "SHA256SUMS.txt"
        checksum_file.write_text("0" * 64 + "  firmware.bin\n")
        with self.assertRaisesRegex(ReleaseValidationError, "SHA256SUMS.txt does not match"):
            validate_release_directory(self.release_dir)

    def test_release_notes_must_match_version(self):
        (self.release_dir / "RELEASE-NOTES.md").write_text(
            "# Release notes for v9.9.9\n\nUnrelated notes.\n"
        )
        with self.assertRaisesRegex(ReleaseValidationError, "do not match the manifest version"):
            validate_release_directory(self.release_dir)

    def test_manifest_version_and_revision_must_match_source_checkout(self):
        source = self.root / "source"
        source.mkdir()
        (source / "VERSION").write_text("1.2.3")
        git_result = Mock(stdout="0123456789ab\n")
        with patch("scripts.check_release_artifacts.subprocess.run", return_value=git_result):
            validate_release_directory(self.release_dir, project_root=source)

        with patch(
            "scripts.check_release_artifacts.subprocess.run",
            return_value=Mock(stdout="abcdef012345\n"),
        ):
            with self.assertRaisesRegex(ReleaseValidationError, "revision does not match"):
                validate_release_directory(self.release_dir, project_root=source)

        (source / "VERSION").write_text("1.2.4")
        with patch("scripts.check_release_artifacts.subprocess.run", return_value=git_result):
            with self.assertRaisesRegex(ReleaseValidationError, "version does not match VERSION"):
                validate_release_directory(self.release_dir, project_root=source)

    def test_local_absolute_paths_are_detected(self):
        for content in (
            rb"C:\Users\alice\Documents\firmware\src\main.cpp",
            b"/home/alice/build/project/src/main.cpp",
            b"/Users/alice/work/project/firmware.bin",
        ):
            with self.subTest(content=content):
                self.assertTrue(scan_content(content))

    def test_personal_ports_and_private_keys_are_detected(self):
        self.assertIn("numbered COM port", scan_content(b"upload_port=COM14"))
        self.assertIn(
            "recognized credential token",
            scan_content(b"github_pat_" + b"abcdefghijklmnopqrstuvwxyz0123456789"),
        )
        self.assertIn(
            "private-key PEM block",
            scan_content(
                b"-----BEGIN EC PRIVATE KEY-----\n"
                b"VGhpcyBpcyBhIGZha2UgcHJpdmF0ZSBrZXkgYmxvY2sgZm9yIHRlc3Rz\n"
                b"VGhpcyBpcyBhbm90aGVyIGZha2UgcHJpdmF0ZSBrZXkgbGluZQ==\n"
                b"-----END EC PRIVATE KEY-----"
            ),
        )
        self.assertIn(
            "private-key PEM block",
            scan_content(
                b"-----BEGIN OPENSSH PRIVATE KEY-----\n"
                b"VGhpcyBpcyBhIGZha2UgcHJpdmF0ZSBrZXkgYmxvY2sgZm9yIHRlc3Rz\n"
                b"VGhpcyBpcyBhbm90aGVyIGZha2UgcHJpdmF0ZSBrZXkgbGluZQ==\n"
                b"-----END OPENSSH PRIVATE KEY-----"
            ),
        )
        self.assertEqual(scan_content(b"-----BEGIN EC PRIVATE KEY-----"), [])

    def test_non_local_paths_and_port_placeholders_are_not_flagged(self):
        self.assertEqual(
            scan_content(
                b"https://github.com/project/releases and /api/devices; use COMx"
            ),
            [],
        )

    def test_local_path_from_the_current_build_is_detected(self):
        self.assertTrue(
            scan_content(
                str(self.root / "private" / "build.cpp").encode(),
                project_root=self.root,
            )
        )

    def test_build_info_is_independent_of_project_directory(self):
        definitions = []
        build_info = Path(__file__).resolve().parents[1] / "build_info.py"
        for directory_name in ("first-build-location", "second-build-location"):
            project_dir = self.root / directory_name
            project_dir.mkdir()
            (project_dir / "VERSION").write_text("1.2.3", encoding="ascii")

            class BuildEnvironment:
                def subst(self, variable):
                    return str(project_dir) if variable == "$PROJECT_DIR" else "esp32dev"

                def Append(self, **kwargs):
                    self.defines = kwargs["CPPDEFINES"]

            environment = BuildEnvironment()

            def fake_git(command, **kwargs):
                return "0123456789ab\n" if "rev-parse" in command else ""

            with patch("subprocess.check_output", side_effect=fake_git):
                with contextlib.redirect_stdout(io.StringIO()):
                    runpy.run_path(
                        str(build_info),
                        init_globals={"Import": lambda _: None, "env": environment},
                    )
            definitions.append(environment.defines)

        self.assertNotEqual(
            self.root / "first-build-location",
            self.root / "second-build-location",
        )
        self.assertEqual(definitions[0], definitions[1])

    def test_archive_rejects_unapproved_entries(self):
        archive_path = self.root / "bad.zip"
        with ZipFile(archive_path, "w") as archive:
            for name in REQUIRED_FILES:
                archive.writestr(name, b"content")
            archive.writestr("compile_commands.json", b"[]")
        with self.assertRaisesRegex(ReleaseValidationError, "compile_commands.json"):
            validate_release_archive(archive_path)


if __name__ == "__main__":
    unittest.main()
