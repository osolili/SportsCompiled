import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "runtime"
TESTS_DIR = Path(__file__).resolve().parent


def find_cxx():
    env_cxx = os.environ.get("CXX")
    if env_cxx:
        return env_cxx
    for candidate in ("clang++", "clang++-21", "g++"):
        found = shutil.which(candidate)
        if found:
            return found
    local_clang = (
        ROOT
        / "third_party"
        / "gcc15"
        / "root"
        / "usr"
        / "lib"
        / "llvm-21"
        / "bin"
        / "clang++"
    )
    if local_clang.is_file():
        return str(local_clang)
    return None


class HardwareTests(unittest.TestCase):
    def run_cpp_test(self, name, sources):
        cxx = find_cxx()
        if cxx is None:
            self.skipTest("no C++ compiler found")

        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / name
            cmd = [cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", f"-I{RUNTIME}"]
            gcc_install_dir = os.environ.get("GCC_INSTALL_DIR")
            if not gcc_install_dir:
                local_gcc = (
                    ROOT
                    / "third_party"
                    / "gcc15"
                    / "root"
                    / "usr"
                    / "lib"
                    / "gcc"
                    / "x86_64-linux-gnu"
                    / "15"
                )
                if local_gcc.is_dir() and "third_party/gcc15" in cxx:
                    gcc_install_dir = str(local_gcc)
            if gcc_install_dir and "clang" in Path(cxx).name:
                cmd.append(f"--gcc-install-dir={gcc_install_dir}")
            cmd.extend([str(src) for src in sources])
            cmd.extend(["-o", str(binary)])

            compile_result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(compile_result.returncode, 0, compile_result.stderr)

            run_result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run_result.returncode, 0, run_result.stderr)

    def test_processor_interface_and_interrupt_controllers(self):
        self.run_cpp_test(
            "test_processor_interface",
            [
                TESTS_DIR / "test_processor_interface.cpp",
                RUNTIME / "hw" / "processor_interface.cpp",
                RUNTIME / "hw" / "interrupt_controllers.cpp",
                RUNTIME / "hw" / "dsp_controller.cpp",
                RUNTIME / "hw" / "mi_controller.cpp",
                RUNTIME / "hw" / "exi_controller.cpp",
            ],
        )

    def test_exi_and_si_controllers(self):
        self.run_cpp_test(
            "test_exi_si",
            [
                TESTS_DIR / "test_exi_si.cpp",
                RUNTIME / "hw" / "processor_interface.cpp",
                RUNTIME / "hw" / "exi_controller.cpp",
                RUNTIME / "hw" / "si_controller.cpp",
            ],
        )

    def test_dsp_and_mi_controllers(self):
        self.run_cpp_test(
            "test_dsp_mi",
            [
                TESTS_DIR / "test_dsp_mi.cpp",
                RUNTIME / "hw" / "processor_interface.cpp",
                RUNTIME / "hw" / "dsp_controller.cpp",
                RUNTIME / "hw" / "mi_controller.cpp",
            ],
        )

    def test_ios_kernel(self):
        self.run_cpp_test(
            "test_ios_hle",
            [
                TESTS_DIR / "test_ios_hle.cpp",
                RUNTIME / "hle" / "ios_kernel.cpp",
            ],
        )


if __name__ == "__main__":
    unittest.main()
