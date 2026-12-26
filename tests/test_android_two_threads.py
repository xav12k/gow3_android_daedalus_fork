"""Two threads for the drawing: the hand-over itself, and when the start script leaves the second one off."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = (ROOT / 'tools/android/bionic/run-bionic.sh').read_text()


class TwoThreads(unittest.TestCase):
    def test_hand_over(self):
        cxx, fmt = shutil.which('g++'), ROOT / 'third_party/FEX/External/fmt/include'
        if not cxx or not (fmt / 'fmt/format.h').is_file():
            self.skipTest('needs g++ and the fmt submodule')
        with tempfile.TemporaryDirectory() as directory:
            program = str(Path(directory) / 'draw-pipe')
            built = subprocess.run([cxx, '-std=c++23', '-O2', '-UNDEBUG', '-DFMT_HEADER_ONLY', '-pthread', '-Igpu/shim',
                                    '-Igpu/shadps4', f'-I{fmt}', 'tests/test_draw_pipe.cpp', '-o', program],
                                   cwd=ROOT, capture_output=True, text=True, timeout=120)
            self.assertEqual(built.returncode, 0, built.stderr[-3000:])
            ran = subprocess.run([program], capture_output=True, text=True, timeout=120)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)

    def game(self, out, lib, state, code):
        """One start of the game: the real lines of run-bionic.sh around a game that writes `state` and ends with `code`."""
        begin = SCRIPT.index('two_threads="$out/two-threads"')
        end = SCRIPT.index('# Now and then the second thread')
        after = SCRIPT[SCRIPT.index('# A crash (not a stop from outside'):]
        script = f'''set -eu
out={out}; runtime={lib}; GOW3_TRY_TWO_THREADS=1
{SCRIPT[begin:end]}
echo "pipe=$GOW3_DRAW_PIPE"
sh -c '[ -z "{state}" ] || [ "$GOW3_DRAW_PIPE" = 0 ] || echo {state} > "$GOW3_DRAW_PIPE_STATE"; exit {code}' && code=0 || code=$?
{after}'''
        ran = subprocess.run(['sh', '-c', script], capture_output=True, text=True, timeout=20)
        self.assertEqual(ran.returncode, code, ran.stderr)
        return re.search('pipe=(.*)', ran.stdout).group(1), ran.stdout

    def test_left_off_after_a_crash(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'lib').mkdir()
            library = root / 'lib/libgow3gpu.so'
            library.write_bytes(b'one')
            play = lambda state, code: self.game(root, root, state, code)
            self.assertEqual(play('kept', 0)[0], 'try')         # a good match
            self.assertEqual(play('kept', 137)[0], 'try')       # closed from outside: not a crash
            self.assertEqual(play('off', 139)[0], 'try')        # a crash without the second thread
            self.assertEqual(play('kept', 139)[0], 'try')       # a crash with it
            pipe, text = play('', 0)
            self.assertEqual(pipe, '0')
            self.assertIn('off, the game stopped with them last time', text)
            self.assertEqual(play('', 0)[0], '0')               # and it stays off
            library.write_bytes(b'a newer version')
            self.assertEqual(play('trying', 137)[0], 'try')     # frozen in the test, closed by hand
            self.assertEqual(play('', 0)[0], '0')

    def test_labels_without_waiting(self):
        """Its trial ends with the game two times, or the game crashes with it: off until a new version."""
        begin, end = SCRIPT.index('label_trial="$out'), SCRIPT.index('# Now and then the second thread')
        after = SCRIPT[SCRIPT.index('# A crash (not a stop from outside'):]
        with tempfile.TemporaryDirectory() as directory:
            def play(state, code, version='one'):
                script = f'''set -eu
out={directory}; two_threads=$out/two; two_threads_for={version}
{SCRIPT[begin:end]}
echo "trial=${{GOW3_LABEL_TRIAL:-none}}"
[ -z "{state}" ] || [ -z "${{GOW3_LABEL_TRIAL:-}}" ] || echo {state} > "$GOW3_LABEL_TRIAL"
code={code}
{after}'''
                ran = subprocess.run(['sh', '-c', script], capture_output=True, text=True, timeout=20)
                self.assertEqual(ran.returncode, code, ran.stderr)
                return 'trial=none' not in ran.stdout
            self.assertTrue(play('kept', 0))
            self.assertTrue(play('trying', 137))  # closed while it was tried: once is nothing
            self.assertTrue(play('trying', 137))
            self.assertFalse(play('', 0))
            self.assertFalse(play('', 0))
            self.assertTrue(play('off', 139, 'two'))  # a crash without it
            self.assertTrue(play('kept', 139, 'two'))
            self.assertFalse(play('', 0, 'two'))


if __name__ == '__main__':
    unittest.main()
