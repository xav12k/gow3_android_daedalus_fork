"""Ahead-of-time code: the list of changed places agrees with the source, and the on-phone script builds, reuses, repairs and gives up."""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tools/android/aot')]
import make_catalog
import native_code

COMPILER = '''#!%s
import hashlib, json, os, sys
a = dict(zip(sys.argv[1:], sys.argv[2:]))
assert open(a['--boot'], 'rb').read(8) == b'BBPROBE5'
if os.path.exists(os.path.join(os.path.dirname(a['--so']), 'break')):
    print('no way'); sys.exit(9)
print('BBR-PROGRESS compile 1 2')
data = b'\\x7fELF\\x02' + bytes(13) + (183).to_bytes(2, 'little') + (open(a['--extra-entries'], 'rb').read() if '--extra-entries' in a else b'')
open(a['--so'], 'wb').write(data)
json.dump({'abi_version': 2, 'so_sha256': hashlib.sha256(data).hexdigest(), 'unit_count': 5}, open(a['--so'][:-3] + '.json', 'w'))
open(a['--stats'], 'w').write('units with bbr_trap (unsupported ops): 0 (0.00%%)\\n')
''' % sys.executable


class Catalog(unittest.TestCase):
    # Only 01.00 is translated: without the functions of 01.22 (..._122), and with the addresses of 01.00 for those of the version (spot.loop).
    source = re.sub(r'\bspot\.(\w+)', lambda m: m[1].upper(), re.sub(
        r'^static \w+ \w+_122\([^\n]*\{\n.*?^\}\n', '', (ROOT / 'src/runtime_wwe2k23.c').read_text(), flags=re.S | re.M))

    def test_every_hook_of_the_source_is_in_the_list(self):
        used = set(re.findall(r'guest_cpu_hook\(\(uintptr_t\)(?:base|image)\+(\w+),([\w-]+),', self.source))
        listed = {(name, size) for name, size, _ in make_catalog.HOOKS}
        self.assertEqual(used, listed)
        self.assertEqual(len(re.findall(r'\bguest_cpu_hook\(', self.source)), len(used), 'a hook at a place the test does not see')

    def test_hooks_go_on_only_at_listed_places(self):
        listed = {re.split(r'[+-]', r)[0] for _, _, resumes in make_catalog.HOOKS for r in resumes}
        named = set(re.findall(r'regs->rip=\(uintptr_t\)image\+(\w+)', self.source)) - {'function'}
        for pair in re.findall(r'regs->rip=\(uintptr_t\)image\+\([^?;]*\?\s*(\w+)\s*:\s*(\w+)\)', self.source):
            named |= set(pair)
        self.assertGreaterEqual(len(named), 8)
        self.assertLessEqual(named, listed)

    def test_addresses_and_changes(self):
        text = make_catalog.make(self.source)
        self.assertIn('hook 2df05d9 6 regs resume=2df07a0,2df0612,2df23a7\n', text)
        self.assertIn('hook 1b3079f 6 regs\n', text)
        writes = re.findall(r'^w (\w+) (\w{8})$', text, re.M)
        self.assertEqual(len(writes), 12)
        targets = {int(at, 16) + 4 + struct.unpack('<i', bytes.fromhex(b))[0] for at, b in writes}
        self.assertEqual(targets, {0x511ef84, 0x511ef88, 0x511ef8c})


class OnThePhone(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.write('boot.bin', b'G3PROBE5 the game')
        self.write('catalog.txt', b'group x\n')
        self.write('compiler', COMPILER.encode()).chmod(0o755)
        self.write('cpuinfo', b'Features\t: fp asimd crc32 atomics fphp asimdhp asimdrdm\n')
        self.write('meminfo', b'MemAvailable: 3500000 kB\n')
        self.out = self.folder / 'native'

    def write(self, name, data):
        path = self.folder / name
        path.write_bytes(data)
        return path

    def run_script(self, *more):
        f = self.folder
        return subprocess.run([sys.executable, str(ROOT / 'scripts/native_code.py'), '--out', str(self.out), '--boot', str(f / 'boot.bin'), '--game', str(f),
                               '--compiler', str(f / 'compiler'), '--bundle', str(f), '--catalog', str(f / 'catalog.txt'), '--misses', str(f / 'misses.log'),
                               '--cpuinfo', str(f / 'cpuinfo'), '--meminfo', str(f / 'meminfo'), *more], capture_output=True, text=True)

    def test_once_then_kept_until_something_changes(self):
        first = self.run_script()
        self.assertEqual((first.returncode, first.stdout.strip()), (0, str(self.out / 'game.so')), first.stderr)
        self.assertIn('AOT progress: 51', first.stderr)
        self.assertRegex(first.stderr, r'AOT parts: \d+ \d+')
        self.assertRegex(first.stderr, r'armv8\.2, [1-4] at a time')
        self.assertFalse((self.out / 'compiler-input.bin').exists())
        self.assertNotIn('translating', self.run_script().stderr)
        self.write('catalog.txt', b'group y\n')
        self.assertIn('translating', self.run_script().stderr)
        (self.out / 'game.so').write_bytes(b'damaged')
        self.assertIn('translating', self.run_script().stderr)

    def test_after_an_end_in_between_it_takes_less_memory(self):
        self.out.mkdir()
        (self.out / 'running').touch()
        text = self.run_script().stderr
        self.assertIn('ended in between', text)
        self.assertFalse((self.out / 'running').exists())

    def test_workers(self):
        self.assertEqual([native_code.workers(f'MemAvailable: {mb * 1024} kB\n', 4) for mb in (1300, 2000, 2300, 3500, 9000)], [1, 1, 2, 4, 4])
        self.assertEqual(native_code.workers('MemAvailable: 9000000 kB\n', 3), 3)

    def phone(self, clocks, sensors=()):
        cpus, zones = self.folder / 'cpu', self.folder / 'thermal'
        zones.mkdir(exist_ok=True)
        for i, clock in enumerate(clocks):
            path = cpus / f'cpu{i}/cpufreq'
            path.mkdir(parents=True, exist_ok=True)
            for name in ('cpuinfo_max_freq', 'scaling_max_freq'):
                (path / name).write_text(f'{clock}\n')
        for i, (kind, degrees) in enumerate(sensors):
            (zones / f'thermal_zone{i}').mkdir(exist_ok=True)
            (zones / f'thermal_zone{i}/type').write_text(kind)
            (zones / f'thermal_zone{i}/temp').write_text(f'{degrees * 1000}\n')
        return native_code.Cooling(cpus, zones)

    def test_the_cores_for_the_translation(self):
        little = [1804000] * 4
        self.assertEqual(sorted(self.phone(little + [2496000] * 3 + [2918000]).cores), [4, 5, 6])  # Snapdragon 7+ Gen 2
        self.assertEqual(sorted(self.phone([2016000] * 3 + [2803000] * 4 + [3187000]).cores), [3, 4, 5, 6])  # 8 Gen 2
        self.assertEqual(sorted(self.phone([2000000] * 6 + [2400000] * 2).cores), list(range(8)))  # Dimensity 6300: too few fast ones
        self.assertEqual(native_code.Cooling(self.folder / 'none', self.folder / 'none').cores, [])

    def test_fewer_cores_while_the_phone_is_hot(self):
        clocks = [1804000] * 4 + [2496000] * 3 + [2918000]
        def heat(cooling, degrees):
            for sensor in cooling.sensors:
                sensor.write_text(f'{degrees * 1000}\n')
        phone = self.phone(clocks, [('cpu-0-0', 60), ('cpu-1-0', 60), ('battery', 99)])
        self.assertEqual((len(phone.sensors), phone.target, phone.step(100)), (2, 3, False))
        heat(phone, 90)
        self.assertEqual([phone.step(t) for t in (101, 105, 112, 200)], [True, False, False, False])  # two stay
        heat(phone, 83)
        self.assertFalse(phone.step(300))
        heat(phone, 75)
        self.assertEqual((phone.step(301), phone.target), (True, 3))
        for zone in (self.folder / 'thermal').iterdir():
            (zone / 'type').write_text('hidden')
        phone = self.phone(clocks)
        limit = self.folder / 'cpu/cpu5/cpufreq/scaling_max_freq'
        limit.write_text('1113000')
        self.assertEqual((phone.temperature(), phone.step(100), phone.target), (None, True, 2))
        limit.write_text('2496000')
        self.assertEqual((phone.step(110), phone.step(121), phone.target), (False, True, 3))
        self.assertIn('3 of 3 cores, clock 100 %', str(phone))

    def test_the_cores_reach_the_whole_process_group(self):
        have = sorted(os.sched_getaffinity(0))
        if len(have) < 2:
            self.skipTest('one core')
        cooling = self.phone([1])
        cooling.cores, cooling.target = have[:2], 1
        group = subprocess.Popen(['sh', '-c', 'sleep 20 & sleep 20; wait'], start_new_session=True)
        self.addCleanup(group.wait)
        self.addCleanup(os.killpg, group.pid, 9)
        time.sleep(0.3)
        cooling.apply(group.pid)
        masks = [os.sched_getaffinity(int(p.name)) for p in Path('/proc').glob('[0-9]*') if self.group(p) == group.pid]
        self.assertGreaterEqual(len(masks), 3)
        self.assertTrue(all(mask == {have[0]} for mask in masks), masks)
        self.assertEqual(sorted(os.sched_getaffinity(0)), have)

    @staticmethod
    def group(process):
        try:
            return os.getpgid(int(process.name))
        except OSError:
            return None

    def test_with_little_memory_it_goes_on_with_fewer_workers(self):
        slow = COMPILER.replace("print('BBR-PROGRESS", """f = a['--so'] + '.runs'
n = open(f).read().split() if os.path.exists(f) else []
open(f, 'w').write(' '.join(n + [a['--jobs']]))
if len(n) < 2:
    import time
    open('%s/meminfo', 'w').write('MemAvailable: 300000 kB\\n'); time.sleep(30)
print('BBR-PROGRESS""" % self.folder, 1)
        self.write('compiler', slow.encode()).chmod(0o755)
        self.write('meminfo', b'MemAvailable: 9000000 kB\n')
        done = threading.Event()
        def phone():  # puts other apps away after a moment
            while not done.wait(3):
                self.write('meminfo', b'MemAvailable: 1500000 kB\n')
        helper = threading.Thread(target=phone)
        helper.start()
        result = self.run_script()
        done.set()
        helper.join()
        self.assertEqual(result.returncode, 0, result.stderr)
        jobs = [int(x) for x in (self.out / 'game.so.runs').read_text().split()]
        self.assertEqual(len(jobs), 3, result.stderr)
        self.assertEqual(jobs[1:], [max(1, jobs[0] - 1), max(1, jobs[0] - 2)])
        self.assertIn('it goes on with less', result.stderr)

    def test_parts_of_an_earlier_start_count(self):
        kept = native_code.kept_parts('reuse: 128 of 256 shards kept from an earlier run, 128 to recompile (30.8 of 61.6 MB of x86 code)')
        self.assertEqual(kept, (128, 256))
        self.assertAlmostEqual(native_code.percent('BBR-PROGRESS compile 0 3082455000', kept), 5 + 92 / 2)
        self.assertAlmostEqual(native_code.percent('BBR-PROGRESS compile 3082455000 3082455000', kept), 97)
        self.assertEqual(native_code.finished_parts('BBR-PROGRESS compile 0 3082455000', kept), (128, 256))
        self.assertEqual(native_code.finished_parts('BBR-PROGRESS compile 1541227500 3082455000', kept), (192, 256))
        self.assertIsNone(native_code.finished_parts('BBR-PROGRESS lift 1 2', kept))
        self.assertIsNone(native_code.kept_parts('reused'))

    def test_a_long_part_is_explained(self):
        self.write('compiler', COMPILER.replace("print('BBR-PROGRESS compile 1 2')",
                   "import time\nprint('reuse: 100 of 200 shards kept', flush=True)\nprint('BBR-PROGRESS compile 1 2', flush=True)\ntime.sleep(4)", 1)
                   .encode()).chmod(0o755)
        os.environ['GOW3_AOT_QUIET'] = '2'
        self.addCleanup(os.environ.pop, 'GOW3_AOT_QUIET')
        result = self.run_script()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('AOT parts: 150 200', result.stderr)
        self.assertRegex(result.stderr, r'no new part for \d+ minutes; the compiler worked \d+ s since the last line and has \d+ MB')

    def test_memory_that_stays_short_ends_it_and_keeps_the_parts(self):
        self.write('compiler', ("#!%s\nimport time\nopen('%s/meminfo', 'w').write('MemAvailable: 300000 kB\\n')\ntime.sleep(30)\n"
                                % (sys.executable, self.folder)).encode()).chmod(0o755)
        os.environ['GOW3_AOT_PATIENCE'] = '2'
        self.addCleanup(os.environ.pop, 'GOW3_AOT_PATIENCE')
        result = self.run_script()
        self.assertEqual(result.returncode, 3)
        self.assertIn('the next start goes on', result.stderr)

    def test_a_missing_place_is_added_once(self):
        self.run_script()
        self.write('misses.log', b'miss +0x1a2b kind=jump thread=x tid=1\npanic +0x99 kind=x\n')
        self.assertIn('1 missing places are added: 0x1a2b', self.run_script().stderr)
        self.assertEqual((self.out / 'entries.txt').read_text(), '1a2b\n')
        self.assertFalse((self.folder / 'misses.log').exists())
        self.write('misses.log', b'miss +0x1a2b kind=jump thread=x tid=1\n')
        self.assertEqual(self.run_script().returncode, 4)
        (self.folder / 'misses.log').unlink()
        self.assertEqual(self.run_script().returncode, 4, 'stays off for this version')

    def test_two_quick_ends_turn_it_off_and_a_long_run_forgets_them(self):
        self.run_script()
        self.run_script('--ended', '139', '20')
        self.run_script('--ended', '137', '5')  # stopped by the player
        self.run_script('--ended', '139', '400')
        self.run_script('--ended', '134', '20')
        self.assertEqual(self.run_script().returncode, 0)
        self.run_script('--ended', '139', '30')
        self.assertEqual(self.run_script().returncode, 4)

    def test_what_the_phone_must_have(self):
        self.write('meminfo', b'MemAvailable: 900000 kB\n')
        self.assertEqual(self.run_script().returncode, 3)
        self.write('meminfo', b'MemAvailable: 3500000 kB\n')
        self.write('cpuinfo', b'Features\t: fp asimd\nFeatures\t: fp asimd\n')
        self.assertEqual(self.run_script().returncode, 3)

    def test_a_failure_shows_what_the_compiler_said(self):
        self.out.mkdir()
        (self.out / 'break').touch()
        result = self.run_script()
        self.assertEqual((result.returncode, result.stdout), (1, ''))
        self.assertIn('AOT: compiler: no way', result.stderr)

    def start(self, setting, probe, **more):
        """The end of run-bionic.sh, from the translation on, with a made-up game program."""
        script = (ROOT / 'tools/android/bionic/run-bionic.sh').read_text()
        part = script[script.index('native="$files/native-code"'):]
        base, runtime = self.folder / 'base', self.folder / 'arm64'
        (runtime / 'aot').mkdir(parents=True, exist_ok=True)
        (base / 'scripts').mkdir(parents=True, exist_ok=True)
        fake = f"import sys, runpy\nsys.argv += ['--cpuinfo', '{self.folder}/cpuinfo', '--meminfo', '{self.folder}/meminfo'] if '--boot' in sys.argv else []\n" \
               f"runpy.run_path('{ROOT}/scripts/native_code.py', run_name='__main__')\n"
        (base / 'scripts/native_code.py').write_text(fake)
        (runtime / 'aot/libbbrecomp.so').write_text(more.pop('compiler', COMPILER))
        (runtime / 'aot/libbbrecomp.so').chmod(0o755)
        (runtime / 'aot/catalog.txt').write_text('group x\n')
        self.write('probe', ('#!/bin/sh\n' + probe).encode()).chmod(0o755)
        (self.folder / 'out').mkdir(exist_ok=True)
        self.write('out/boot-linked.bin', b'G3PROBE5 the game')
        head = f"""set -eu; files={self.folder}; base={base}; runtime={runtime}; python={sys.executable}; out={self.folder}/out; game={self.folder}
probe={self.folder}/probe; two_threads=$out/two; LD_LIBRARY_PATH=; turnip=x; chip=y; setting() {{ echo {setting}; }}; exec 2>&1
"""
        return subprocess.Popen(['sh', '-c', head + part], stdout=subprocess.PIPE, text=True, start_new_session=True)

    def test_the_start_script(self):
        shows = 'echo "library=${BB_AOT:-none} path=$LD_LIBRARY_PATH"; exit %d'
        off = self.start('0', shows % 0).communicate()[0]
        self.assertIn('library=none path=\n', off)
        on = self.start('1', shows % 22)
        text = on.communicate()[0]
        self.assertIn(f'library={self.out}-code/game.so path={self.folder}/arm64/aot/lib:', text)
        self.assertIn('The next start adds it', text)
        self.assertEqual(on.returncode, 22)
        for _ in range(2):
            self.start('1', shows % 139).communicate()
        self.assertIn('library=none', self.start('1', shows % 0).communicate()[0])

    def test_after_a_long_translation_the_game_waits_for_the_player(self):
        os.environ['GOW3_AOT_LONG'] = '0'
        self.addCleanup(os.environ.pop, 'GOW3_AOT_LONG')
        first = self.start('1', 'echo "the game runs"; exit 0')
        self.assertNotIn('the game runs', first.communicate()[0])
        self.assertEqual(first.returncode, 30)
        self.assertIn('the game runs', self.start('1', 'echo "the game runs"; exit 0').communicate()[0])

    def test_the_compiler_ends_with_the_app(self):
        slow = '#!%s\nimport os, time\nopen("%s/pid", "w").write(str(os.getpid()))\ntime.sleep(60)\n' % (sys.executable, self.folder)
        shell = self.start('1', 'exit 0', compiler=slow)
        pid = self.folder / 'pid'
        deadline = time.monotonic() + 10
        while not (pid.is_file() and pid.read_text()) and time.monotonic() < deadline:
            time.sleep(0.05)
        shell.kill()
        shell.wait()
        while time.monotonic() < deadline and self.alive(int(pid.read_text())):
            time.sleep(0.1)
        shell.stdout.close()
        self.assertFalse(self.alive(int(pid.read_text())))

    @staticmethod
    def alive(pid):
        try:
            return Path(f'/proc/{pid}/stat').read_text().rpartition(')')[2].split()[0] != 'Z'
        except OSError:
            return False

    def test_newer_processors(self):
        old = 'Features : fp asimd crc32 atomics fphp asimdhp asimdrdm'
        new = old + ' flagm lrcpc ilrcpc uscat'
        self.assertEqual(native_code.processor(new + '\n' + new), 'armv8.4')
        self.assertEqual(native_code.processor(new + '\n' + old), 'armv8.2')


if __name__ == '__main__':
    unittest.main()
