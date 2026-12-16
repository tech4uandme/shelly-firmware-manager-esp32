import contextlib
import io
import json
from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import patch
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
            if name == "manifest.json":
                path.write_text(json.dumps({"version": "1.2.3", "buildEnvironment": "esp32dev"}))
            else:
                path.write_bytes(b"approved release content")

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
            "private-key PEM block",
            scan_content(
                b"-----BEGIN EC PRIVATE KEY-----\n"
                b"VGhpcyBpcyBhIGZha2UgcHJpdmF0ZSBrZXkgYmxvY2sgZm9yIHRlc3Rz\n"
                b"VGhpcyBpcyBhbm90aGVyIGZha2UgcHJpdmF0ZSBrZXkgbGluZQ==\n"
                b"-----END EC PRIVATE KEY-----"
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
