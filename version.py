# PlatformIO pre-script: puts the git commit and build date in the firmware as FW_BUILD
# ("6dc772d 30 Nov 18:32"). Settings -> SYSTEM shows it on the Build row, so you can check
# the tablet runs the build you think it does. A + after the commit means uncommitted changes.
import os
import re
import subprocess
import time

Import("env")  # noqa: F821  (provided by PlatformIO)


def git(*args):
    try:
        return subprocess.check_output(
            ["git", *args], cwd=env.subst("$PROJECT_DIR"), stderr=subprocess.DEVNULL, text=True  # noqa: F821
        ).strip()
    except Exception:
        return ""


commit = git("rev-parse", "--short=7", "HEAD") or "nogit"
if git("status", "--porcelain", "--untracked-files=no"):
    commit += "+"  # built from uncommitted changes
stamp = time.strftime("%d %b %H:%M").lstrip("0")

version = os.environ.get("FW_VERSION", "").strip()
if not version:
    version = git("describe", "--tags", "--exact-match") or "0.0.0-dev"
if version.startswith("v"):
    version = version[1:]
variant = env.subst("$PIOENV")  # noqa: F821
if variant not in ("tab5", "tab5x"):
    variant = "tab5"

pin = os.environ.get("OAR_PUBLIC_KEY_HEX", "").strip().lower()
if pin:
    if not re.fullmatch(r"04[0-9a-f]{128}", pin):
        raise ValueError("OAR_PUBLIC_KEY_HEX must be an uncompressed P-256 point")
    env.Append(CPPDEFINES=[("OAR_PUBLIC_KEY_HEX", env.StringifyMacro(pin))])  # noqa: F821

env.Append(  # noqa: F821
    CPPDEFINES=[
        ("FW_BUILD", env.StringifyMacro(f"{commit} {stamp}")),  # noqa: F821
        ("FW_VERSION", env.StringifyMacro(version)),  # noqa: F821
        ("FW_VARIANT", env.StringifyMacro(variant)),  # noqa: F821
    ]
)
