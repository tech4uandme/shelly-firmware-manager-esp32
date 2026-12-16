Import("env")

import re
import subprocess
from pathlib import Path


project_dir = Path(env.subst("$PROJECT_DIR"))
version = (project_dir / "VERSION").read_text(encoding="ascii").strip()
if not re.fullmatch(r"\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?", version):
    raise ValueError("VERSION must contain a semantic version such as 0.1.0")

try:
    revision = subprocess.check_output(
        ["git", "-C", str(project_dir), "rev-parse", "--short=12", "HEAD"],
        stderr=subprocess.DEVNULL,
        text=True,
    ).strip()
    dirty = subprocess.check_output(
        ["git", "-C", str(project_dir), "status", "--porcelain", "--untracked-files=normal"],
        stderr=subprocess.DEVNULL,
        text=True,
    ).strip()
    if dirty:
        revision += "-dirty"
except (OSError, subprocess.CalledProcessError):
    revision = "unknown"
    print("[build info] Git revision unavailable; firmware will report unknown")

environment = env.subst("$PIOENV")
env.Append(
    CPPDEFINES=[
        ("SFM_FIRMWARE_VERSION", f'\\"{version}\\"'),
        ("SFM_GIT_REVISION", f'\\"{revision}\\"'),
        ("SFM_BUILD_ENVIRONMENT", f'\\"{environment}\\"'),
    ]
)
print(
    f"[build info] version={version}, revision={revision}, "
    f"environment={environment}"
)
