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
    def run_cpp_test(self, name, sources, extra_includes=()):
        cxx = find_cxx()
        if cxx is None:
            self.skipTest("no C++ compiler found")

        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / name
            base_flags = ["-Wall", "-Wextra", "-Werror", f"-I{RUNTIME}"]
            for inc in extra_includes:
                base_flags.append(f"-I{inc}")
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
                base_flags.append(f"--gcc-install-dir={gcc_install_dir}")

            objects = []
            for idx, src in enumerate(sources):
                src_path = Path(src)
                obj_path = Path(directory) / f"{idx}_{src_path.stem}.o"
                if src_path.suffix == ".c":
                    compile_cmd = [cxx, "-x", "c", "-std=c11", *base_flags, "-c", str(src_path), "-o", str(obj_path)]
                else:
                    compile_cmd = [cxx, "-std=c++20", *base_flags, "-c", str(src_path), "-o", str(obj_path)]
                res = subprocess.run(compile_cmd, capture_output=True, text=True)
                self.assertEqual(res.returncode, 0, res.stderr)
                objects.append(str(obj_path))

            link_cmd = [cxx]
            if gcc_install_dir and "clang" in Path(cxx).name:
                link_cmd.append(f"--gcc-install-dir={gcc_install_dir}")
            link_cmd.extend([*objects, "-o", str(binary)])
            link_result = subprocess.run(link_cmd, capture_output=True, text=True)
            self.assertEqual(link_result.returncode, 0, link_result.stderr)

            run_result = subprocess.run([str(binary)], cwd=directory, capture_output=True, text=True)
            self.assertEqual(run_result.returncode, 0, run_result.stderr)

    def test_audio_clock(self):
        self.run_cpp_test("test_audio_clock", [TESTS_DIR / "test_audio_clock.cpp"])

    def test_golf_shot(self):
        self.run_cpp_test("test_golf_shot", [TESTS_DIR / "test_golf_shot.cpp"])

    def test_boxing_hit(self):
        self.run_cpp_test("test_boxing_hit", [TESTS_DIR / "test_boxing_hit.cpp"])

    def test_baseball_hit(self):
        self.run_cpp_test("test_baseball_hit", [TESTS_DIR / "test_baseball_hit.cpp"])

    def test_frame_timing(self):
        self.run_cpp_test("test_frame_timing", [TESTS_DIR / "test_frame_timing.cpp"])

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
                RUNTIME / "hw" / "audio_interface.cpp",
                RUNTIME / "hw" / "dsp_controller.cpp",
                RUNTIME / "hw" / "mi_controller.cpp",
            ],
        )

    def test_ax_mixer(self):
        self.run_cpp_test(
            "test_ax_mixer",
            [
                TESTS_DIR / "test_ax_mixer.cpp",
                RUNTIME / "hw" / "ax_mixer.cpp",
            ],
        )

    def test_ios_kernel(self):
        self.run_cpp_test(
            "test_ios_hle",
            [
                TESTS_DIR / "test_ios_hle.cpp",
                RUNTIME / "hle" / "bt_hci_device.cpp",
                RUNTIME / "hle" / "ios_kernel.cpp",
            ],
        )

    def test_bluetooth_remote_fixture(self):
        self.run_cpp_test(
            "test_bt_remote_fixture",
            [
                TESTS_DIR / "test_bt_remote_fixture.cpp",
                RUNTIME / "hle" / "bt_hci_device.cpp",
            ],
        )

    def test_wiimote_linux(self):
        self.run_cpp_test(
            "test_wiimote_linux",
            [
                TESTS_DIR / "test_wiimote_linux.cpp",
                RUNTIME / "startup_probe" / "wiimote_linux.cpp",
            ],
        )

    def test_extracted_disc(self):
        self.run_cpp_test(
            "test_extracted_disc",
            [
                TESTS_DIR / "test_extracted_disc.cpp",
                RUNTIME / "hle" / "extracted_disc.cpp",
            ],
        )

    def test_video_and_gx_interfaces(self):
        self.run_cpp_test(
            "test_video_gx",
            [
                TESTS_DIR / "test_video_gx.cpp",
                RUNTIME / "hw" / "processor_interface.cpp",
                RUNTIME / "hw" / "video_interface.cpp",
                RUNTIME / "hw" / "gx_interface.cpp",
            ],
        )

    def test_host_context_fibers(self):
        wiicompiled_rt = ROOT / "third_party" / "wiicompiled" / "runtime"
        self.run_cpp_test(
            "test_host_context",
            [
                TESTS_DIR / "test_host_context.cpp",
                wiicompiled_rt / "src" / "host_context.cpp",
                wiicompiled_rt / "third_party" / "libco" / "libco.c",
            ],
            extra_includes=[
                wiicompiled_rt / "include",
                wiicompiled_rt / "third_party" / "libco",
            ],
        )


if __name__ == "__main__":
    unittest.main()
