# PlatformIO pre-script: puts the git commit and build date in the firmware as FW_BUILD
# ("6dc772d 30 Nov 18:32"). Settings -> SYSTEM shows it on the Build row, so you can check
# the tablet runs the build you think it does. A + after the commit means uncommitted changes.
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
env.Append(CPPDEFINES=[("FW_BUILD", env.StringifyMacro(f"{commit} {stamp}"))])  # noqa: F821
