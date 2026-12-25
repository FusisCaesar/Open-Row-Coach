"""Check Tab5 translations without requiring the embedded toolchain."""
from pathlib import Path
import re
import unittest


SRC = Path(__file__).resolve().parents[1] / "src"
STRING = r'"((?:[^"\\]|\\.)*)"'
PAIR = rf"{STRING}\s*,\s*{STRING}"
INLINE = re.compile(rf"i18n::pick\(\s*{PAIR}\s*\)")
ROW = re.compile(rf"\{{\s*{PAIR}\s*\}}")
# A percent followed by a space occurs in plain text (e.g. "20% to update").
FORMAT = re.compile(r"%(?:%|[-+#0]*\d*(?:\.\d+)?(?:hh|ll|[hlztjL])?[diuoxXfFeEgGaAcsp])")


class TranslationTest(unittest.TestCase):
    def test_display_strings(self):
        for path in SRC.glob("*.cpp"):
            source = path.read_text(encoding="utf-8")
            pairs = INLINE.findall(source)
            if path.name == "i18n.cpp":
                rows = ROW.findall(source)
                self.assertTrue(rows)
                pairs.extend(rows)
            for en, nl in pairs:
                with self.subTest(file=path.name, english=en):
                    self.assertTrue(nl.strip())
                    self.assertTrue(nl.isascii(), "Tab5 display fonts require ASCII")
                    self.assertEqual(FORMAT.findall(en), FORMAT.findall(nl))
