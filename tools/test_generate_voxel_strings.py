#!/usr/bin/env python3
"""Resource-generation acceptance tests for voxel_game localization."""
from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

GENERATOR = Path(__file__).with_name("generate_voxel_strings.py")
REPOSITORY = Path(__file__).resolve().parent.parent


def write_table(resources: Path, directory: str, values: dict[str, str]) -> None:
    root = ET.Element("resources")
    for key, value in values.items():
        node = ET.SubElement(root, "string", name=key)
        node.text = value
    parent = resources / directory
    parent.mkdir(parents=True)
    ET.ElementTree(root).write(parent / "strings.xml", encoding="utf-8",
                               xml_declaration=True)


class StringGenerationTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.resources = self.root / "res"
        self.output = self.root / "generated" / "voxel_strings.hpp"

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def generate(self, resources: Path | None = None) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(GENERATOR), "--resources",
             str(resources or self.resources), "--output", str(self.output)],
            check=False, capture_output=True, text=True, encoding="utf-8")

    def write_pair(self, english: str, translated: str) -> None:
        write_table(self.resources, "values", {"message": english})
        write_table(self.resources, "values-pt-rBR", {"message": translated})

    def test_shipped_tables_generate_complete_utf8_locales(self) -> None:
        result = self.generate(REPOSITORY / "apps" / "voxel_game" / "res")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Generated 173 strings for 2 locale(s): en, pt_BR",
                      result.stdout)
        generated = self.output.read_text(encoding="utf-8")
        self.assertIn('"CONFIGURAÇÕES"', generated)
        self.assertIn('"minério de ferro"', generated)
        self.assertNotIn("missing translation", result.stderr)

    def test_missing_translation_uses_english_fallback(self) -> None:
        write_table(self.resources, "values",
                    {"hello": "Hello", "goodbye": "Goodbye"})
        write_table(self.resources, "values-pt-rBR", {"hello": "Olá"})
        result = self.generate()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("pt_BR: 1 missing translation(s)", result.stderr)
        generated = self.output.read_text(encoding="utf-8")
        portuguese = generated.split("k_ptBR", 1)[1].split("inline Locale", 1)[0]
        self.assertIn('"Olá"', portuguese)
        self.assertIn('"Goodbye"', portuguese)

    def test_positional_reordering_preserves_argument_types(self) -> None:
        self.write_pair("SEED %1$u | NAME %2$s", "NOME %2$s | SEED %1$u")
        result = self.generate()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('"NOME %2$s | SEED %1$u"',
                      self.output.read_text(encoding="utf-8"))

    def test_nonpositional_reordering_and_type_changes_are_rejected(self) -> None:
        for translated in ("%2$s", "%s %u", "%u"):
            with self.subTest(translated=translated):
                self.temporary.cleanup()
                self.setUp()
                self.write_pair("%1$u", translated)
                result = self.generate()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("pt_BR:message", result.stderr)

    def test_unsafe_or_ambiguous_printf_formats_are_rejected(self) -> None:
        cases = (
            ("%u", "%s"),                 # changed argument type
            ("%s %u", "%u %s"),          # unsafe non-positional reorder
            ("%1$u %2$s", "%1$u %s"),  # mixed positional styles
            ("%1$u %1$u", "%1$u %1$u"),  # duplicate position
            ("%2$u", "%2$u"),            # missing argument one
            ("%*u", "%*u"),              # unmodelled width argument
            ("%n", "%n"),                # not a printable format
            ("%q", "%q"),                # malformed placeholder
        )
        for english, translated in cases:
            with self.subTest(english=english, translated=translated):
                self.temporary.cleanup()
                self.setUp()
                self.write_pair(english, translated)
                result = self.generate()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("message", result.stderr)


if __name__ == "__main__":
    unittest.main()
