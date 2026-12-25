"""Keep the web app, service and recording analysis in Open-Row-Coach-Analysis."""
from fnmatch import fnmatchcase
from pathlib import Path
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]
ANALYSIS_PATHS = (
    "render.y*ml", "requirements.txt", "tools/stroke_view/*", "tools/demo/*",
    "tools/stroke_view.py", "tools/accounts.py", "tools/analyse.py", "tools/anatomy.py",
    "tools/compare_nk.py", "tools/export.py", "tools/gps_lag.py", "tools/highlights.py",
    "tools/mailer.py", "tools/oars.py", "tools/overview.py", "tools/replay.py",
    "tools/rowing_fit.py", "tools/rowing_laps.py", "tools/strava*.py",
    "tests/*.test.js", "tests/test_admin.py", "tests/test_analysis_cache.py",
    "tests/test_demo.py", "tests/test_oars.py", "tests/test_rate_outliers.py",
    "tests/test_strava*.py",
)


class RepositoryBoundaryTest(unittest.TestCase):
    def test_no_analysis_files(self):
        paths = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT).decode().split("\0")
        misplaced = [p for p in paths if any(fnmatchcase(p.lower(), pat) for pat in ANALYSIS_PATHS)]
        self.assertFalse(misplaced, "Move these paths to Open-Row-Coach-Analysis:\n" + "\n".join(misplaced))


if __name__ == "__main__":
    unittest.main()
