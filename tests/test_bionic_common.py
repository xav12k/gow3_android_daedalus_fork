"""The PS4 functions games other than God of War III use, on the PC that builds the app.

Compiles the runtime without its GPU, codec, audio and pad parts (tests/runtime_stubs.c)."""
from paths import ROOT
import platform
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

LEFT_OUT = {'runtime_ajm', 'runtime_audio', 'runtime_audio_bionic', 'runtime_mp3', 'runtime_pad', 'runtime_videodec'}
CC = shutil.which('gcc') or shutil.which('clang')


class EngineNames(unittest.TestCase):
    def test_every_function_name_has_an_import_id(self):
        """A function without an ID in *_names.inc cannot be found by any game."""
        known = set()
        for f in ('import_names.inc', 'engine_names.inc'):
            known |= set(re.findall(r'\{"[^"]+","([^"]+)"\}', (ROOT / 'src' / f).read_text()))
        tables = re.compile(r'RuntimeExport\s+\w+\s*\[\]\s*=\s*\{(.*?)\n\};', re.S)
        for source in sorted((ROOT / 'src').glob('runtime*.c')):
            for table in tables.findall(source.read_text()):
                names = set(re.findall(r'\{\s*"([A-Za-z_]\w*)"\s*,', table))
                self.assertFalse(names - known, f'{source.name}: run tools/make_engine_names.py')


@unittest.skipUnless(CC and platform.machine() == 'x86_64' and platform.system() == 'Linux', 'needs a compiler for x86-64 Linux')
class CommonFunctions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / 'common-test'
        sources = [str(p) for p in sorted((ROOT / 'src').glob('runtime*.c')) if p.stem not in LEFT_OUT]
        built = subprocess.run([CC, '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-pthread', f'-I{ROOT}', f'-I{ROOT}/src',
                                str(ROOT / 'tests/test_common.c'), str(ROOT / 'tests/runtime_stubs.c'), *sources,
                                '-lm', '-o', str(cls.exe)], capture_output=True, text=True)
        assert built.returncode == 0, built.stderr

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_case(self, *args):
        with tempfile.TemporaryDirectory() as folder:
            return subprocess.run([str(self.exe), *(args or (folder,))], capture_output=True, text=True, timeout=60)

    def test_contracts(self):
        r = self.run_case()
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr)
        self.assertIn('PASS: functions other games use', r.stdout)
        self.assertIn('MISSING MODULE: the game wants to load /app0/x.prx', r.stdout)

    def test_graphics_memory_in_a_file(self):
        if shutil.disk_usage(self.tmp.name).free < 6 << 30:
            self.skipTest('needs 6 GB of free storage')
        r = self.run_case('--memory-file', str(Path(self.tmp.name) / 'graphics-memory.bin'))
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr)
        self.assertIn('memory file ok', r.stdout)
        # Without a place for the file the memory stays where it was.
        r = subprocess.run([str(self.exe), '--split', '128'], env={'GOW3_MEMORY_FILE': '/none/file'}, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_memory_split_follows_the_game(self):
        for flexible, direct in ((0, 5184), (128, 5056), (448, 4736)):
            with self.subTest(flexible=flexible):
                r = self.run_case('--split', str(flexible))
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn(f'direct {direct} flexible {flexible}\n', r.stdout)


if __name__ == '__main__':
    unittest.main()
