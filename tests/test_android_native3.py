"""Host execution of native regression tests for the selective android3 port."""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class Android3NativeTests(unittest.TestCase):
    def test_native_settings_pad_edges_and_dialogs(self):
        cc, cxx = shutil.which('cc'), shutil.which('g++')
        if not cc or not cxx:
            self.skipTest('Host C/C++ compiler unavailable')
        cases = [
            (cxx, '-std=c++20', ['tests/test_graphics_settings.cpp', 'gpu/shim/gow3_settings.cpp']),
            (cxx, '-std=c++20', ['tests/test_speed_test.cpp']),
            (cxx, '-std=c++20', ['tests/test_labels.cpp']),
            (cxx, '-std=c++20', ['tests/test_coarse.cpp']),
            (cxx, '-std=c++20', ['tests/test_chip_rescue.cpp']),
            (cxx, '-std=c++20', ['tests/test_gpu_mode.cpp']),
            (cxx, '-std=c++20', ['-Igpu/shadps4', 'tests/test_reuse.cpp']),
            (cxx, '-std=c++20', ['tests/test_area.cpp']),
            (cxx, '-std=c++20', ['tests/test_thread_profile.cpp']),
            (cxx, '-std=c++20', ['tests/test_pad_input.cpp']),
            (cc, '-std=c11', ['tests/test_services.c']),
            (cc, '-std=c11', ['tests/test_wwe2k23_clock.c', '-lm']),
            (cc, '-std=c11', ['tests/test_wwe2k23_materials.c', '-lm']),
            (cc, '-std=c11', ['tests/test_wwe2k23_videos.c', '-lm']),
            (cc, '-std=c11', ['tests/test_wwe2k23_version.c', '-lm']),
            (cc, '-std=c11', ['tests/test_stuck_loading.c', '-lm']),
            (cc, '-std=c11', ['tests/test_picture_size.c', '-lm']),
        ]
        with tempfile.TemporaryDirectory() as directory:
            # The shaders of the frame generation, as C++ (motion_shaders_to_cpp.py).
            subprocess.run([sys.executable, 'tests/motion_shaders_to_cpp.py', directory], cwd=ROOT, check=True)
            cases.append((cxx, '-std=c++20', [f'-I{directory}', '-Itests', '-Wno-unused-function', 'tests/test_motion_shaders.cpp']))
            for index, (compiler, standard, sources) in enumerate(cases):
                executable = str(Path(directory) / f'test-{index}')
                built = subprocess.run([compiler, standard, '-O2', '-Wall', '-Wextra', '-Werror',
                                        '-pthread', '-I.', '-Isrc', '-Igpu/shim', *sources, '-o', executable],
                                       cwd=ROOT, capture_output=True, text=True, timeout=60)
                self.assertEqual(built.returncode, 0, built.stderr)
                ran = subprocess.run([executable], cwd=directory, capture_output=True, text=True, timeout=120)
                self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
