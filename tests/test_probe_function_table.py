import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "probe_function_table.py"
spec = importlib.util.spec_from_file_location("probe_function_table", SCRIPT)
table = importlib.util.module_from_spec(spec)
spec.loader.exec_module(table)


def metadata(address, mask):
    return {"entryPoint": address, "build": {
        "symbol": f"func_{address:08X}", "nonvolatileFprWriteMask": mask}}


class DispatchTableTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.mapped = Path(root.name) / "generated test"
        self.functions = self.mapped / "functions"
        self.functions.mkdir(parents=True)
        self.output = Path(root.name) / "probe"
        for addr in ("80001234", "80001000", "80001200", "80001500"):
            (self.functions / f"func_{addr}.cpp").write_text("// test")
        functions = [metadata(0x80001234, 1 << 31), metadata(0x80001000, 0), metadata(0x80001200, 0)]
        del functions[-1]["build"]["nonvolatileFprWriteMask"]
        (self.mapped / "translation.json").write_text(json.dumps({"functions": functions}))

    def test_orders_symbols_and_keeps_conservative_masks_when_unknown(self):
        table.generate(self.mapped, self.output, None)
        self.assertEqual((self.output / "all_guest_functions.inc").read_text().splitlines(), [
            "PROBE_FUNCTION(80001000, func_80001000, 0x00000000u)",
            "PROBE_FUNCTION(80001200, func_80001200, 0xFFFFC000u)",
            "PROBE_FUNCTION(80001234, func_80001234, 0x80000000u)",
            "PROBE_FUNCTION(80001500, func_80001500, 0xFFFFC000u)",
        ])

    def test_rebuilds_only_shards_with_a_newer_input(self):
        table.generate(self.mapped, self.output, None)
        files = sorted((self.output / "unity_shards").glob("*.cpp"))
        self.assertEqual(len(files), 72)
        self.assertIn('func_80001000.cpp"', files[0].read_text())
        for path in (files[0], files[1]):
            os.utime(path, ns=(1, 1))
        os.utime(self.functions / "func_80001200.cpp", ns=(0, 0))
        table.generate(self.mapped, self.output, None)
        self.assertGreater(files[0].stat().st_mtime_ns, 1)
        self.assertEqual(files[1].stat().st_mtime_ns, 1)

    def test_selected_symbols_must_be_unique_and_match_sources(self):
        subset = self.mapped / "subset"
        entry = "PROBE_FUNCTION(80001234, func_80001234)"
        subset.write_text(f"// header\n{entry} // comment\n")
        table.generate(self.mapped, self.output, subset)
        self.assertEqual((self.output / "subset_guest_functions.inc").read_text(),
                         "PROBE_FUNCTION(80001234, func_80001234, 0x80000000u)\n")
        self.assertFalse((self.output / "unity_shards").exists())
        for bad in ("", f"{entry}\n{entry}", entry.replace("func_80001234", "func_80001000"),
                    "PROBE_FUNCTION(80009999, func_80009999)", "invalid"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                subset.write_text(bad)
                table.generate(self.mapped, self.output, subset)

    def test_rejects_ambiguous_metadata_and_invalid_registers(self):
        item = metadata(0x80001000, 0)
        mismatched = metadata(0x80001004, 0)
        mismatched["build"]["symbol"] = "func_80001000"
        bad_masks = [-1, 1, 1 << 32, 1 << 13, "0", None, False]
        for functions in [[item, item], [mismatched], *[[metadata(0x80001000, m)] for m in bad_masks]]:
            with self.subTest(data=functions), self.assertRaises(ValueError):
                table.register_masks({"functions": functions})
