#!/usr/bin/env python3
"""One detector for a whole game log: lists every problem it can find at once, not only the last one.

Usage: python3 tools/log_check.py <android-game.log | logs .zip>

It reports: why the game stopped (STOP lines, GPU assertions, device lost, guest/host faults), every
missing PS4 function grouped by library, damaged game files, frozen loading, and GPU warnings that
come back often. The exit code is 1 when the log shows a stop."""
import re, sys, zipfile
from collections import Counter, defaultdict

STOPS = [
    (r'^STOP: (.*)', 'Game stopped'),
    (r'<Critical> ([\w./]+:\d+) (\w+): Assertion Failed!?(.*)', 'GPU check failed'),
    (r'(?i)(device lost|VK_ERROR_DEVICE_LOST|ErrorDeviceLost)', 'Graphics chip lost'),
    (r'^(Guest fault.*|Host fault.*|Fault \(signal.*)', 'Crash'),
    (r'(?i)out of (device|host) memory', 'Out of memory'),
    (r'^Missing object \d+: (.*)', 'Missing object'),
]
KNOWN = {  # fixes that are already in this build, by the place that stopped
    'vk_scheduler.h:769': 'too much command data for one recording block: recorded directly now (fixed since 0.3.0-wwe2k19)',
    'ReserveRecordData': 'too much command data for one recording block: recorded directly now (fixed since 0.3.0-wwe2k19)',
}

def read(path):
    if path.endswith('.zip'):
        with zipfile.ZipFile(path) as z:
            names = [n for n in z.namelist() if n.endswith('android-game.log')] or [n for n in z.namelist() if n.endswith('.log')]
            return '\n'.join(z.read(n).decode('utf-8', 'replace') for n in names)
    return open(path, encoding='utf-8', errors='replace').read()

def check(text):
    lines = text.splitlines()
    found, missing, warnings, waits, damaged = [], defaultdict(list), Counter(), Counter(), []
    for i, line in enumerate(lines, 1):
        for pattern, what in STOPS:
            m = re.search(pattern, line)
            if m:
                detail = m.group(0).strip()
                known = next((v for k, v in KNOWN.items() if k in line), None)
                found.append((i, what, detail, known))
        m = re.match(r'MISSING: ([^#\s]+)#(\S+)', line)
        if m:
            missing[m.group(2)].append(m.group(1))
        m = re.search(r'<(Warning|Error)> ([\w./]+:\d+) (\w+)', line)
        if m and 'CollectImageFormatInfo' not in line and 'Extension' not in line:
            warnings[f'{m.group(2)} {m.group(3)}'] += 1
        m = re.match(r"Runtime: still waiting for event flag '([^']*)'", line)
        if m:
            waits[m.group(1)] += 1
        if re.search(r'(?i)(damaged data|EMPTY FILE|starts with zeros|cannot read|scrambled)', line):
            damaged.append((i, line.strip()))
    return found, missing, warnings, waits, damaged

def main():
    if len(sys.argv) != 2:
        print(__doc__); return 2
    found, missing, warnings, waits, damaged = check(read(sys.argv[1]))
    print(f'== Stops and crashes: {len(found)}')
    for i, what, detail, known in found:
        print(f'  line {i}: {what}: {detail}' + (f'\n           -> {known}' if known else ''))
    total = sum(len(v) for v in missing.values())
    print(f'== Missing PS4 functions: {total} in {len(missing)} libraries')
    for lib, names in sorted(missing.items(), key=lambda kv: -len(kv[1])):
        print(f'  {lib}: {len(names)}')
    print(f'== Damaged game data: {len(damaged)}')
    for i, line in damaged[:30]:
        print(f'  line {i}: {line}')
    print(f'== GPU warnings and errors: {sum(warnings.values())}')
    for k, n in warnings.most_common(15):
        print(f'  {n}x {k}')
    print(f'== Threads still waiting (loading that stood still): {sum(waits.values())}')
    for k, n in waits.most_common(10):
        print(f'  {n}x {k}')
    return 1 if any(w in ('Game stopped', 'GPU check failed', 'Graphics chip lost', 'Crash') for _, w, _, _ in found) else 0

if __name__ == '__main__':
    sys.exit(main())
