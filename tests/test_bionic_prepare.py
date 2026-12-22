"""Byte parity of native preparation with the existing GoW3 Python pipeline."""
from paths import ROOT
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from bionic_prepare_fixture import EXPORT, Module, synthetic_game, write_game
from prepare import parse_self


class BionicPrepareParity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.native = ROOT/'out/host/gow3-prepare'
        if not cls.native.is_file():
            raise unittest.SkipTest('Build the host tool with tools/android/bionic/build_prepare.sh host')

    def compare(self, path, root):
        py = root/'py'
        native = root/'native'
        env = dict(os.environ, PYTHONPATH=str(ROOT/"scripts"))
        a = subprocess.run([sys.executable, str(ROOT/'tools/android/inputs/prepare_game.py'), str(path), str(py)],
                           env=env, text=True, capture_output=True)
        b = subprocess.run([str(self.native), str(path), str(native)], env=env, text=True, capture_output=True)
        self.assertEqual(b.returncode, a.returncode, f'Python: {a.stderr}\nNative: {b.stderr}')
        if a.returncode == 0:
            self.assertIn("Game image:", b.stdout)
        if a.returncode == 0:
            for name in ['boot-linked.bin','content.bin','game-source.json']:
                self.assertEqual((native/name).read_bytes(), (py/name).read_bytes(), name)
            self.assertEqual((native/'eboot.elf').read_bytes(), bytes(parse_self((path/'eboot.bin').read_bytes())[0]))
        return a, b

    def test_synthetic_game_imports_relocations_tls_and_marker_reuse(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            game = write_game(root/'game', *synthetic_game())
            a, _ = self.compare(game, root)
            self.assertEqual(a.returncode, 0, a.stderr)
            self.compare(game, root)
            # Patch compilation needs the decoded ELF even when the base image cache matches.
            (root/'native/eboot.elf').unlink()
            self.compare(game, root)

    def test_user_content_parameters(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            game = write_game(root/'game', *synthetic_game(), params={
                'USER_DEFINED_PARAM_1': 0, 'USER_DEFINED_PARAM_2': 100,
                'USER_DEFINED_PARAM_3': 0xffffffff, 'USER_DEFINED_PARAM_4': 42})
            a, _ = self.compare(game, root)
            self.assertEqual(a.returncode, 0, a.stderr)

    def test_damaged_image_and_missing_module_fail(self):
        for missing in ['eboot.bin','sce_module/libc.prx']:
            with self.subTest(missing=missing), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                game = write_game(root/'game', *synthetic_game())
                (game/missing).unlink()
                a, _ = self.compare(game, root)
                self.assertNotEqual(a.returncode, 0)
                self.assertFalse((root/'native/game-source.json').exists())

    def test_modules_are_those_the_game_needs_dependencies_first(self):
        """Another game ships other modules: only libc.prx is fixed, and what nothing needs stays out."""
        def small(needed=()):
            m = Module({1: ('libc', 1)}, {0: ('libc', 1)}, needed=needed)
            m.symbols.append(('hhhhhhhhhhh#B#A', EXPORT, 1, 0x10, 4))
            return m
        cases = [
            ({}, [], ['libc.prx', 'libSceFios2.prx'], []),
            ({'libExtra.prx': small()}, ['libExtra.prx', 'libSceNet.prx'],
             ['libc.prx', 'libExtra.prx', 'libSceFios2.prx'], []),
            ({'libA.sprx': small(['libB.prx']), 'libB.prx': small(['libA.sprx', 'libc.prx']), 'libPlugin.prx': small()},
             ['libA.sprx'], ['libc.prx', 'libB.prx', 'libA.sprx', 'libSceFios2.prx'], ['libPlugin.prx']),
            (None, [], ['libc.prx'], []),  # no libSceFios2.prx at all
        ]
        for extra, fios_needs, order, unused in cases:
            with self.subTest(order=order), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                main, libc, fios = synthetic_game()
                fios.needed = fios_needs
                game = write_game(root/'game', main, libc, fios)
                if extra is None:
                    (game/'sce_module/libSceFios2.prx').unlink()
                for name, data in (extra or {}).items():
                    (game/'sce_module'/name).write_bytes(data.build_self())
                (game/'sce_module/readme.txt').write_text('not a module')
                a, b = self.compare(game, root)
                self.assertEqual(a.returncode, 0, a.stderr)
                for out in (a.stdout, b.stdout):
                    line = next(l for l in out.splitlines() if l.startswith('Linked modules: '))
                    self.assertEqual([part.split('@')[0].split()[-1] for part in line.split(';')[0].split(', ')], order)
                    self.assertEqual(f"(not linked): {', '.join(unused)}" in out, bool(unused))

    def test_thread_variables_reached_by_relocation(self):
        """Module id, offset in the module's block, and offset from the TCB (the program only)."""
        def main_tls(m):
            m.rela += [(0x158, 16, 0, 0), (0x160, 17, 0, 4), (0x168, 18, 0, 4)]
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            main, libc, fios = synthetic_game(main_tls)
            fios.tls = True
            fios.rela += [(0x1020, 16, 0, 0), (0x1028, 17, 0, 24)]
            a, b = self.compare(write_game(root/'game', main, libc, fios), root)
            self.assertEqual(a.returncode, 0, a.stderr)
            data = (root/'native/boot-linked.bin').read_bytes()
            size = struct.unpack_from('<Q', data, 8)[0]
            image = data[-size:]
            self.assertEqual(struct.unpack_from('<3q', image, 0x158), (1, 4, 4 - 32))
            base = int(b.stdout.split('libSceFios2.prx@0x')[1].split(';')[0].split(',')[0], 16)
            self.assertEqual(struct.unpack_from('<2q', image, base + 0x1020), (3, 24))

    def test_own_init_env_runs_when_it_does_something(self):
        """A libc whose _init_env is more than RET keeps it: capabilities 3 instead of 1."""
        for code, flags in ((b'\xc3', 1), (b'\x90', 3)):
            with self.subTest(code=code), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                a, _ = self.compare(write_game(root/'game', *synthetic_game(init_env=code)), root)
                self.assertEqual(a.returncode, 0, a.stderr)
                self.assertEqual(struct.unpack_from('<Q', (root/'native/boot-linked.bin').read_bytes(), 8 + 40)[0], flags)

    def test_empty_sfo_fails_without_cached_image(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            game = write_game(root/'game', *synthetic_game())
            (game/'sce_sys/param.sfo').write_bytes(b'')
            a, _ = self.compare(game, root)
            self.assertNotEqual(a.returncode, 0)
            self.assertFalse((root/'native/game-source.json').exists())


if __name__ == '__main__':
    unittest.main()
