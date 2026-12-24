# PlatformIO pre-script: puts the git commit and build date in the firmware as FW_BUILD ("6dc772d 30 Nov 18:32").
# The stick shows it under the ID on its big-ID page, to check a stick runs the build you think it does.
import os
import re
import subprocess
import time

Import("env")  # noqa: F821  (provided by PlatformIO)


def git(*args):
    try:
        return subprocess.check_output(["git", *args], cwd=env.subst("$PROJECT_DIR"), stderr=subprocess.DEVNULL, text=True).strip()  # noqa: F821
    except Exception:
        return ""


commit = git("rev-parse", "--short=7", "HEAD") or "nogit"
if git("status", "--porcelain", "--untracked-files=no"):
    commit += "+"  # built from uncommitted changes
stamp = time.strftime("%d %b %H:%M").lstrip("0")
version = os.environ.get("FW_VERSION", "").strip().removeprefix("v")
if not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", version):
    version = "dev"
if len(version) > 23 or (version != "dev" and any(int(n) > 0xFFFFFFFF for n in version.split("."))):
    raise ValueError("FW_VERSION does not fit the oar update protocol")

pin = os.environ.get("OAR_PUBLIC_KEY_HEX", "").strip().lower()
if pin:
    if not re.fullmatch(r"04[0-9a-f]{128}", pin):
        raise ValueError("OAR_PUBLIC_KEY_HEX must be an uncompressed P-256 point")
    env.Append(CPPDEFINES=[("OAR_PUBLIC_KEY_HEX", env.StringifyMacro(pin))])  # noqa: F821

env.Append(CPPDEFINES=[  # noqa: F821
    ("FW_BUILD", env.StringifyMacro(f"{commit} {stamp}")),  # noqa: F821
    ("FW_VERSION", env.StringifyMacro(version)),  # noqa: F821
])
