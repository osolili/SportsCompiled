import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "ogws_function_map.py"


class FunctionMapTests(unittest.TestCase):
    def run_converter(self, contents):
        with tempfile.TemporaryDirectory() as directory:
            fixture = Path(directory) / "symbols.txt"
            fixture.write_text(contents, encoding="utf-8-sig")
            return subprocess.run(
                [sys.executable, SCRIPT, fixture], capture_output=True, text=True
            )

    def test_selects_sorts_and_deduplicates_code_functions(self):
        result = self.run_converter(
            "// synthetic symbol metadata\n"
            "\n"
            "Later = .text:0x80000010; // type:function size:0x4 scope:local\n"
            "First = .init:0x80000004; // type:function\n"
            "Alias = .init:0x80000004; // type:function\n"
            "pad_00_80000008_init = .init:0x80000008; // type:function\n"
            "SomeLabel = .text:0x8000000C; // type:label\n"
            "Data = .init:0x80000018; // type:object\n"
            "OutsideCode = .data:0x80000020; // type:function\n"
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "80000004\n80000010\n")

    def test_malformed_symbol_never_emits_a_partial_map(self):
        result = self.run_converter(
            "Valid = .text:0x80000004; // type:function\n"
            "Invalid = .text:0x800000d; // type:function\n"
        )
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, "")
        self.assertIn("unrecognized symbol on line 2", result.stderr)

    def test_rejects_unaligned_and_empty_maps(self):
        for contents, error in (
            ("Bad = .text:0x80000001; // type:function\n", "unaligned function address"),
            ("Label = .init:0x80000000; // type:label\n", "no function symbols"),
        ):
            with self.subTest(error=error):
                result = self.run_converter(contents)
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stdout, "")
                self.assertIn(error, result.stderr)


if __name__ == "__main__":
    unittest.main()
