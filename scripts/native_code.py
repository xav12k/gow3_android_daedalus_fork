#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Ahead-of-time code: translates the player's own game (x86-64) to ARM64 once, on the phone, with bb-recomp (ducvd89), and keeps the result.
After scripts/aot_local.py of God of War III 3.0.0 and the Bloodborne app. The library is made from the game's program: it stays in the
app's private folder and is never copied anywhere.

Prints the path of the library and ends with 0. Any other end means: start the game the usual way.
  3  this phone, its free memory or storage is not enough          4  turned off after it failed for this game
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

FLAGS = ('--target', 'aarch64', '--no-callee-saved', '-O1', '--no-nice', '--progress', '--resume')
# Many small parts take as long as few big ones, but a worker holds only one (about 0.25 GB instead of 0.85 with 64), and less is lost
# when the phone ends the app in between.
PARTS = 256
# After a translation that took longer (seconds) the game does not start by itself: nobody may be there, and it would run all night.
LONG = float(os.environ.get('GOW3_AOT_LONG', 180))
STAGES = {'scan': (0, 1), 'discover': (1, 2), 'lift': (3, 2), 'compile': (5, 92), 'variants': (97, 1), 'link': (98, 1), 'json': (99, 0.5)}
NEEDED = {'fp', 'asimd', 'crc32', 'atomics', 'fphp', 'asimdhp', 'asimdrdm'}  # armv8.2, what the translated code uses without asking
NEWER = {'flagm', 'lrcpc', 'ilrcpc', 'uscat'}  # armv8.4
MOST_FAILURES = 2  # starts that ended at once with the translated code
MB = 1 << 20
# While it translates: with less free memory (MB) than this the phone soon ends the app, so one worker less goes on with the finished parts.
SHORT, SHORT_ALONE, ENOUGH = 800, 450, 1200
QUIET = float(os.environ.get('GOW3_AOT_QUIET', 600))  # seconds without a finished part until the log says what the compiler does
PATIENCE = float(os.environ.get('GOW3_AOT_PATIENCE', 600))  # seconds until there is enough memory again


class NotHere(Exception):
    """This phone cannot do it now."""


def say(text):
    print('AOT: ' + text, file=sys.stderr, flush=True)


def digest(path):
    with open(path, 'rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def read_json(path):
    try:
        value = json.loads(path.read_text())
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def write_json(path, value):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, sort_keys=True) + '\n')
    temporary.replace(path)


def processor(cpuinfo):
    """The --host profile for a processor: what every core can do counts."""
    features = [set(line.partition(':')[2].split()) for line in cpuinfo.splitlines() if line.startswith('Features')]
    if not features:
        raise NotHere('the abilities of the processor are unknown')
    common = set.intersection(*features)
    if NEEDED - common:
        raise NotHere('this processor is too old, it lacks ' + ', '.join(sorted(NEEDED - common)))
    return 'armv8.4' if NEWER <= common else 'armv8.2'


def fast_cores(root=Path('/sys/devices/system/cpu')):
    speeds = []
    for path in root.glob('cpu[0-9]*/cpufreq/cpuinfo_max_freq'):
        try:
            speeds.append(int(path.read_text()))
        except (OSError, ValueError):
            pass
    return sum(speed > 1.15 * min(speeds) for speed in speeds) or len(speeds) or 4 if speeds else 4


def number(path):
    try:
        return int(path.read_text())
    except (OSError, ValueError):
        return 0


class Cooling:
    """Keeps the translation on the cores that do the most for their heat, and on fewer of them while the phone is hot: a hot phone slows
    all of them down, for longer. After FF7Recomp for Android (GPL-3.0, GameBuild.java), measured there on a Snapdragon 8 Gen 2: as much
    was translated on the four middle cores as on all of them, 7 degrees cooler; the small cores add little but heat, a single fastest
    one does the least for its power. The temperature is the mean of the sensors of the processor. A phone that does not show them tells
    by the clock it still allows."""
    HOT, COOL = 86, 80          # degrees
    SLOWED, FREE = 0.60, 0.85   # of the full clock
    DOWN, UP = 10, 20           # seconds between two changes

    def __init__(self, cpus=Path('/sys/devices/system/cpu'), zones=Path('/sys/class/thermal')):
        self.cpus, self.changed = cpus, 0.0
        speeds = {int(path.name[3:]): number(path / 'cpufreq/cpuinfo_max_freq') for path in cpus.glob('cpu[0-9]*')}
        speeds = {cpu: speed for cpu, speed in speeds.items() if speed}
        self.cores = []
        if speeds:
            top, low = max(speeds.values()), min(speeds.values())
            alone = list(speeds.values()).count(top) == 1
            rest = sorted((cpu for cpu in speeds if not (alone and speeds[cpu] == top)), key=lambda cpu: -speeds[cpu])
            middle = [cpu for cpu in rest if speeds[cpu] > 1.15 * low]
            self.cores = middle if len(middle) >= 3 else rest
        self.full = speeds
        self.target = len(self.cores)
        self.sensors = []
        try:
            for zone in zones.glob('thermal_zone*'):
                if (zone / 'type').read_text().startswith('cpu') and number(zone / 'temp'):
                    self.sensors.append(zone / 'temp')
        except OSError:
            pass

    def temperature(self):
        values = [value / 1000 for value in map(number, self.sensors) if 0 < value < 150000]
        return sum(values) / len(values) if values else None

    def clock(self):
        """The part of the full clock that the phone allows its middle cores."""
        parts = [number(self.cpus / f'cpu{cpu}/cpufreq/scaling_max_freq') / self.full[cpu] for cpu in self.cores]
        return min(parts) if parts and min(parts) > 0 else None

    def step(self, now):
        """Returns whether the number of cores changed."""
        warm, clock = self.temperature(), self.clock()
        hot = warm >= self.HOT if warm is not None else clock is not None and clock < self.SLOWED
        cool = warm <= self.COOL if warm is not None else clock is None or clock >= self.FREE
        if hot and self.target > 2 and now - self.changed >= self.DOWN:
            self.target -= 1
        elif cool and self.target < len(self.cores) and now - self.changed >= self.UP:
            self.target += 1
        else:
            return False
        self.changed = now
        return True

    def apply(self, group):
        """All threads of a process group, those that began in between too."""
        if len(self.cores) < 2:
            return
        allowed = set(self.cores[:self.target])
        for process in Path('/proc').glob('[0-9]*'):
            try:
                if os.getpgid(int(process.name)) != group:
                    continue
                for thread in (process / 'task').iterdir():
                    os.sched_setaffinity(int(thread.name), allowed)
            except (OSError, ValueError):
                pass

    def __str__(self):
        warm, clock = self.temperature(), self.clock()
        return (f'{self.target} of {len(self.cores)} cores' + (f', {warm:.0f} C' if warm is not None else '')
                + (f', clock {clock * 100:.0f} %' if clock is not None else ''))


def workers(meminfo, cores):
    """0.5 GB and 0.25 GB for each worker, and more than 1 GB stays free: else the phone ends the app (2026-12-26, with two times 0.85)."""
    found = re.search(r'^MemAvailable:\s*(\d+)', meminfo, re.M)
    free = int(found[1]) / 1024 if found else 2048
    if free < 1200:
        raise NotHere(f'only {free:.0f} MB of memory are free, 1200 are needed: close other apps or restart the phone, then start again')
    return max(1, min(4, cores, int((free - 1700) // 250)))


def missed_places(log):
    """Places the translated code had no entry for, from the log of cpu/aot."""
    try:
        text = log.read_text(errors='replace')
    except OSError:
        return []
    return sorted({int(x, 16) for x in re.findall(r'^miss \+(0x[0-9a-fA-F]+)', text, re.M)})


def percent(line, kept=(0, 0)):
    """`kept`: the parts that an earlier start finished, and all. The compiler leaves them out of what it counts, so every start began at
    5 % again although half of the game was translated (2026-12-27)."""
    match = re.match(r'BBR-PROGRESS (\w+) (\d+) (\d+)', line)
    if not match or match[1] not in STAGES:
        return None
    start, weight = STAGES[match[1]]
    done = min(1, int(match[2]) / max(1, int(match[3])))
    if match[1] == 'compile' and kept[1]:
        done = (kept[0] + (kept[1] - kept[0]) * done) / kept[1]
    return start + weight * done


def finished_parts(line, kept):
    """(done, all) of the long stage. One percent is three parts and can take minutes: the screen counts the parts. The compiler counts bytes."""
    match = re.match(r'BBR-PROGRESS compile (\d+) (\d+)', line)
    if not match or not kept[1]:
        return None
    return kept[0] + int((kept[1] - kept[0]) * min(1, int(match[1]) / max(1, int(match[2]))) + 1e-6), kept[1]


def kept_parts(line):
    match = re.match(r'reuse: (\d+) of (\d+) shards kept', line)
    return (int(match[1]), int(match[2])) if match else None


def load(group):
    """What the processes of a group have used: seconds of processor time and MB of memory. A part that takes long can be told from a phone
    that has put the app to sleep."""
    seconds = memory = 0
    for process in Path('/proc').glob('[0-9]*'):
        try:
            if os.getpgid(int(process.name)) != group:
                continue
            fields = (process / 'stat').read_text().rpartition(')')[2].split()
            seconds += (int(fields[11]) + int(fields[12])) / os.sysconf('SC_CLK_TCK')
            memory += int((process / 'statm').read_text().split()[1]) * os.sysconf('SC_PAGE_SIZE') // MB
        except (OSError, ValueError, IndexError):
            pass
    return seconds, memory


def free_memory(meminfo):
    found = re.search(r'^MemAvailable:\s*(\d+)', meminfo, re.M)
    return int(found[1]) // 1024 if found else -1


def compile_library(command, log_path, parent, meminfo, least=0, cooling=None, parts=None):
    """Runs the compiler, says how far it is, and stops it when the app is gone or the memory runs short (the finished parts stay).
    Returns its code, None when the memory ran short. parts['done']: how many parts were finished at most."""
    parts = {} if parts is None else parts
    started, last_said, first, short = time.monotonic(), None, None, []
    kept, last_part, news = (0, PARTS), -1, [time.monotonic()]
    with open(log_path, 'w') as log, subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace',
                                                      start_new_session=True) as compiler:
        def watch():
            seen = checked = 0
            told, used = time.monotonic(), 0.0
            while compiler.poll() is None:
                if cooling and time.monotonic() - checked >= 3:
                    checked = time.monotonic()
                    if cooling.step(checked):
                        say(f'now on {cooling}')
                    cooling.apply(compiler.pid)  # children take it over, but a new thread may have begun before
                free = free_memory(meminfo.read_text())
                if time.monotonic() - max(told, news[0]) >= QUIET:
                    seconds, memory = load(compiler.pid)
                    say(f'no new part for {(time.monotonic() - news[0]) / 60:.0f} minutes; the compiler worked {seconds - used:.0f} s since the last line and '
                        f'has {memory} MB, {free} MB of memory free' + (f', {cooling}' if cooling else ''))
                    told, used = time.monotonic(), seconds
                seen = seen + 1 if 0 <= free < least else 0
                if seen == 3:
                    short.append(free)
                    os.killpg(compiler.pid, signal.SIGKILL)
                    return
                if os.getppid() != parent:
                    os.killpg(compiler.pid, signal.SIGKILL)
                    return
                time.sleep(0.5)
        threading.Thread(target=watch, daemon=True).start()
        for line in compiler.stdout:
            kept = kept_parts(line) or kept
            done = percent(line, kept)
            if done is None:
                log.write(line)
                log.flush()
                continue
            now = time.monotonic()
            if (count := finished_parts(line, kept)) and count[0] != last_part:
                parts['done'] = max(count[0], parts.get('done', 0))
                print(f'AOT parts: {count[0]} {count[1]}', file=sys.stderr, flush=True)
                news[0] = now
                if last_part < 0 or count[0] // 4 != last_part // 4:
                    say(f'part {count[0]} of {count[1]} after {(now - started) / 60:.1f} minutes, {free_memory(meminfo.read_text())} MB of memory free'
                        + (f', {cooling}' if cooling else ''))
                last_part = count[0]
            if first is None and done >= STAGES['compile'][0]:
                first = now, done
            if int(done) != last_said:
                last_said = int(done)
                left = ''
                if first and done - first[1] >= 4:
                    left = f' {max(1, round((now - first[0]) * (100 - done) / (done - first[1]) / 60))}'
                print(f'AOT progress: {last_said}{left}', file=sys.stderr, flush=True)
                if last_said % 5 == 0:
                    say(f'{last_said} % after {(now - started) / 60:.1f} minutes, {free_memory(meminfo.read_text())} MB of memory free' + (f', {cooling}' if cooling else ''))
        code = compiler.wait()
    if short and code:
        say(f'only {short[0]} MB of memory are free after {(time.monotonic() - started) / 60:.1f} minutes, it goes on with less')
        return None
    say(f'translated in {(time.monotonic() - started) / 60:.1f} minutes' if code == 0 else f'the translation stopped with code {code}')
    return code


def wait_for_memory(meminfo, parent):
    """The parts that are done stay. The phone needs a moment to put other apps away."""
    until = time.monotonic() + PATIENCE
    while free_memory(meminfo.read_text()) < ENOUGH:
        if time.monotonic() >= until or os.getppid() != parent:
            raise NotHere(f'only {free_memory(meminfo.read_text())} MB of memory are free: close other apps or restart the phone. '
                          'The finished parts stay, the next start goes on from there')
        time.sleep(1)


def summary(stats, log_path):
    """The lines of the compiler's report that matter for a log."""
    try:
        text = stats.read_text(errors='replace')
    except OSError:
        text = ''
    for line in text.splitlines():
        if re.search(r'unsupported|trap|variant|hook|fail|crash', line, re.I):
            say('report: ' + line.strip()[:300])
    traps = re.search(r'units with bbr_trap \(unsupported ops\):\s*(\d+)', text)
    return int(traps[1]) if traps else None


def verify(library):
    with open(library, 'rb') as stream:
        head = stream.read(20)
    if head[:5] != b'\x7fELF\x02' or int.from_bytes(head[18:20], 'little') != 183:
        raise ValueError('the result is no ARM64 library')
    meta = json.loads(library.with_suffix('.json').read_text())
    if meta.get('abi_version') != 2 or meta.get('so_sha256') != digest(library) or int(meta.get('unit_count', 0)) <= 0:
        raise ValueError('the result does not belong to its description')
    return meta


def build(args, parent):
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    library, stats, report, entries = out / 'game.so', out / 'compile.txt', out / 'report.json', out / 'entries.txt'
    host = processor(args.cpuinfo.read_text())
    with open(args.boot, 'rb') as stream:
        if stream.read(8) != b'G3PROBE5':
            raise ValueError('the prepared game has another format')
    key = hashlib.sha256(json.dumps([FLAGS, host, digest(args.boot), digest(args.catalog), digest(args.compiler)]).encode()).hexdigest()
    known = read_json(report)
    same = known.get('key') == key
    # Places that were missing in the last run become entries. The same place twice: this way does not work for it.
    missed = missed_places(args.misses)
    have = {int(x, 16) for x in entries.read_text().split()} if entries.is_file() else set()
    if same and known.get('off'):
        say('off for this version: ' + known['off'])
        return 4
    if same and missed and set(missed) <= have:
        known['off'] = 'the place ' + ', '.join(hex(x) for x in missed[:4]) + ' stays missing'
        write_json(report, known)
        say('off for this version: ' + known['off'])
        return 4
    if same and known.get('failures', 0) >= MOST_FAILURES and not missed:
        known['off'] = f'the game stopped {known["failures"]} times right after its start'
        write_json(report, known)
        say('off for this version: ' + known['off'])
        return 4
    if same and not missed and library.is_file() and known.get('library') == digest(library):
        say(f'ready, {known["units"]} functions and entries')
        print(library)
        return 0
    if missed:
        say(f'{len(missed)} missing places are added: ' + ', '.join(hex(x) for x in missed[:8]))
        entries.write_text(''.join(f'{x:x}\n' for x in sorted(have | set(missed))))
    report.unlink(missing_ok=True)
    parts = sum(path.stat().st_size for path in out.glob('game.so*'))
    free = shutil.disk_usage(out).free
    if free + parts < 1300 * MB:
        raise NotHere(f'only {free // MB} MB of storage are free, 1300 are needed')
    cooling = Cooling()
    jobs = workers(args.meminfo.read_text(), min(fast_cores(), len(cooling.cores) or 4))
    running = out / 'running'
    if running.exists():
        say('the last translation was ended in between, its finished parts are used')
        if free_memory(args.meminfo.read_text()) < 3000:
            jobs = min(jobs, 2)
    running.touch()
    began = time.monotonic()
    say(f'translating the game once for this phone ({host}, {jobs} at a time, {cooling})')
    image = out / 'compiler-input.bin'
    try:
        shutil.copyfile(args.boot, image)
        with image.open('r+b') as stream:
            stream.write(b'BBPROBE5')
        base = [str(args.compiler), '--boot', str(image), '--game-dir', str(args.game), '--so', str(library), '--stats', str(stats),
                   '--bundle-dir', str(args.bundle), '--variants', str(args.catalog), '--host', host, '--shards', str(PARTS), *FLAGS]
        if entries.is_file():
            base += ['--extra-entries', str(entries)]
        parts, alone = {}, 0
        while True:
            before = parts.get('done', 0)
            code = compile_library([*base, '--jobs', str(jobs)], out / 'compiler.log', parent, args.meminfo, SHORT if jobs > 1 else SHORT_ALONE,
                                   cooling, parts)
            if code is not None:
                break
            # One at a time and still no part got finished: this would go on for ever.
            alone = alone + 1 if jobs == 1 and parts.get('done', 0) <= before else 0
            if alone >= 3:
                raise NotHere('the phone has too little free memory for the next part: close other apps or restart the phone. '
                              'The finished parts stay, the next start goes on from there')
            jobs = max(1, jobs - 1)
            wait_for_memory(args.meminfo, parent)
            say(f'it goes on, {jobs} at a time')
        running.unlink(missing_ok=True)
        if code:
            for line in (out / 'compiler.log').read_text(errors='replace').splitlines()[-15:]:
                say('compiler: ' + line[:300])
            return 1
        meta = verify(library)
    finally:
        image.unlink(missing_ok=True)
    unsupported = summary(stats, out / 'compiler.log')
    write_json(report, {'key': key, 'library': meta['so_sha256'], 'units': meta['unit_count'], 'unsupported': unsupported})
    args.misses.unlink(missing_ok=True)
    if time.monotonic() - began >= LONG:
        (out / 'fresh').touch()
    say(f'ready, {meta["unit_count"]} functions and entries, {library.stat().st_size // MB} MB')
    print(library)
    return 0


def ended(args):
    """After a run: `--ended <code> <seconds>`. Ends right after the start count, a run that lasted clears them."""
    report = args.out / 'report.json'
    known = read_json(report)
    if not known:
        return
    code, seconds = args.ended
    crashed = code in range(131, 137) or code in (1, 21, 139)
    if seconds >= 90:
        known['failures'] = 0
    elif crashed:
        known['failures'] = known.get('failures', 0) + 1
    else:
        return
    write_json(report, known)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--out', type=Path, required=True)
    for name in ('boot', 'game', 'compiler', 'bundle', 'catalog', 'misses'):
        parser.add_argument('--' + name, type=Path)
    parser.add_argument('--cpuinfo', type=Path, default=Path('/proc/cpuinfo'))
    parser.add_argument('--meminfo', type=Path, default=Path('/proc/meminfo'))
    parser.add_argument('--ended', type=int, nargs=2)
    args = parser.parse_args()
    if args.ended:
        ended(args)
        return 0
    try:
        return build(args, os.getppid())
    except NotHere as error:
        say(str(error))
        return 3
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        say(f'failed: {error}')
        return 1


if __name__ == '__main__':
    sys.exit(main())
