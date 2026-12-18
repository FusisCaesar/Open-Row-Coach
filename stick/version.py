# PlatformIO pre-script: puts the git commit and build date in the firmware as FW_BUILD ("6dc772d 30 Nov 18:32").
# The stick shows it under the ID on its big-ID page, to check a stick runs the build you think it does.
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
env.Append(CPPDEFINES=[("FW_BUILD", env.StringifyMacro(f"{commit} {stamp}"))])  # noqa: F821
