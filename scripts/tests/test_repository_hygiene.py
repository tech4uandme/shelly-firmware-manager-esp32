import unittest
from pathlib import Path

from scripts.check_repository_hygiene import scan_path


class RepositoryHygieneTests(unittest.TestCase):
    def test_secret_file_names_are_rejected(self):
        for path in (
            "include/secrets.h",
            "update_metadata_priv.pem",
            "keys/release_private.pem",
            ".env.production",
            "config/credentials.json",
        ):
            with self.subTest(path=path):
                self.assertIn("forbidden secret-file path", scan_path(path, b""))

    def test_private_keys_and_common_tokens_are_rejected(self):
        private_key = (
            b"-----BEGIN EC PRIVATE KEY-----\n"
            b"VGhpcyBpcyBhIGZha2UgcHJpdmF0ZSBrZXkgYmxvY2sgZm9yIHRlc3Rz\n"
            b"VGhpcyBpcyBhbm90aGVyIGZha2UgcHJpdmF0ZSBrZXkgbGluZQ==\n"
            b"-----END EC PRIVATE KEY-----"
        )
        self.assertIn("private-key PEM block", scan_path("key.txt", private_key))
        openssh_key = private_key.replace(b"EC PRIVATE KEY", b"OPENSSH PRIVATE KEY")
        self.assertIn("private-key PEM block", scan_path("key.txt", openssh_key))
        self.assertIn(
            "recognized credential token",
            scan_path("source.txt", b"ghp_" + b"abcdefghijklmnopqrstuvwxyz0123456789"),
        )

    def test_non_secret_paths_and_content_pass(self):
        self.assertEqual(
            scan_path("src/main.cpp", b"https://github.com/example/project"),
            [],
        )

    def test_firmware_build_has_no_license_or_project_server_dependency(self):
        repository_root = Path(__file__).resolve().parents[2]
        source_files = list((repository_root / "src").glob("*.cpp"))
        source_files.extend((repository_root / "include").glob("*.h"))
        for path in source_files:
            text = path.read_text(encoding="utf-8").casefold()
            with self.subTest(path=path.name):
                self.assertNotIn("spottracker.de", text)
                self.assertNotIn("license_check", text)

        platformio_config = (repository_root / "platformio.ini").read_text(
            encoding="utf-8"
        ).casefold()
        self.assertNotIn("spottracker.de", platformio_config)
        self.assertNotIn("upload_port", platformio_config)

    def test_ci_does_not_use_repository_secrets_or_signing_key(self):
        workflow = (
            Path(__file__).resolve().parents[2]
            / ".github"
            / "workflows"
            / "ci.yml"
        ).read_text(encoding="utf-8").casefold()
        self.assertNotIn("secrets.", workflow)
        self.assertNotIn("update_metadata_priv.pem", workflow)
        self.assertIn("-skipupdatemetadata", workflow)


if __name__ == "__main__":
    unittest.main()
