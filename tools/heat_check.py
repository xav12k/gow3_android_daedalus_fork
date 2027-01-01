#!/usr/bin/env python3
"""Lists every heat and FPS problem in one go, instead of one per build.

  python3 tools/heat_check.py game.log         what a log of the phone shows
  python3 tools/heat_check.py --source .       loops in the code that wait without ever sleeping

Each line says what was found, how often, and what it means. Nothing is changed.
"""
import os
import re
import sys


def mean(values):
    return sum(values) / len(values) if values else 0.0


def check_log(path):
    text = open(path, errors="replace").read().splitlines()
    found = []

    def say(what):
        found.append(what)

    # 1. graphics chip busy per picture, in matches (30 FPS: 33.3 ms)
    busy = [float(m.group(1)) for l in text for m in [re.search(r"GPU busy ([\d.]+) ms/frame", l)] if m]
    if busy:
        b = mean(busy[len(busy) // 2:])  # the later half: matches
        if b > 28:
            say(f"GRAPHICS CHIP FULL: it works {b:.1f} ms of every 33.3 ms picture (later half of the log). It never "
                f"rests: this is the main heat, and it is why frame generation stays off.")
        elif b > 22:
            say(f"graphics chip busy: {b:.1f} ms a picture, little room for frame generation (needs < 26 ms).")

    # 2. threads that use most of a core
    hot = {}
    for l in text:
        if l.startswith("Status: game memory") and "processor" in l:
            for name, pct in re.findall(r"([\w:\-\. ]+?) (\d+)%", l.split("processor", 1)[1].split(":", 1)[1]):
                hot.setdefault(name.strip(), []).append(int(pct))
    for name, pcts in sorted(hot.items(), key=lambda kv: -max(kv[1])):
        m = mean(pcts)
        if m >= 50:
            extra = " (the GPU command thread: it spins while it waits, unless 'naps/s' shows)" if "GpuComm" in name else ""
            say(f"BUSY THREAD: {name} uses {m:.0f}% of a core on average, up to {max(pcts)}%{extra}.")
    d_threads = [n for n, p in hot.items() if re.match(r"D-[LHN]\d", n) and mean(p) >= 10]
    if len(d_threads) >= 4:
        say(f"idle job threads: {len(d_threads)} game workers ({', '.join(sorted(d_threads))}) at 10% or more each; "
            f"they yield in a loop when they have nothing to do.")

    # 3. naps of the GPU thread and rests of idle threads (the fixes of this build)
    naps = [float(m.group(1)) for l in text for m in [re.search(r"([\d.]+) naps/s", l)] if m]
    if busy and not naps:
        say("no 'naps/s' in the log: this build has no sleep for the waiting GPU command thread.")
    elif naps and mean(naps) < 1 and any(n.startswith("shadPS4:GpuComm") and mean(p) >= 50 for n, p in hot.items()):
        say("the GPU command thread is still busy but never sleeps (naps/s 0): it spins somewhere else.")
    if not any(l.startswith("Heat: idle game threads") for l in text) and d_threads:
        say("no 'Heat: idle game threads' line: idle threads are not put to sleep in this build.")

    # 4. frame rate in menus
    limits = [int(m.group(1)) for l in text for m in [re.search(r"VideoOut: .*frame limit (\d+) FPS", l)] if m]
    menus = sum(1 for l in text if l.startswith("Status: no match"))
    if limits and limits[0] >= 60 and menus:
        say(f"MENUS AT {limits[0]} FPS: {menus} status lines outside a match at the full limit. 30 there halves the work.")

    # 5. heat and clocks
    temps = [float(m.group(1)) for l in text for m in [re.search(r"Status: battery ([\d.]+) C", l)] if m]
    if len(temps) >= 2:
        say(f"battery {temps[0]:.1f} C -> {temps[-1]:.1f} C (+{temps[-1] - temps[0]:.1f}) over {len(temps)} heat lines"
            + (": WARMING FAST" if temps[-1] - temps[0] >= 3 else ""))
    for l in text:
        caps = re.findall(r"allowed (\d+) of (\d+)", l)
        if any(int(a) < int(b) for a, b in caps):
            say(f"PHONE SLOWS ITSELF DOWN: {l.split('processor', 1)[-1].strip()}")
            break
    full = [l for l in text if l.startswith("Graphics chip:") and "full speed" in l]
    if full:
        say(f"graphics chip asked for full speed {len(full)} times (holds its top clock 90 s each): {full[-1]}")

    # 6. memory taken away and fetched back (costs processor time)
    back = [float(m.group(1)) for l in text for m in [re.search(r"([\d.]+) pages/s fetched back", l)] if m]
    if back and max(back) > 5000:
        say(f"memory pressure: up to {max(back):.0f} pages/s fetched back from swap (the phone decompresses them: "
            f"heat). Close other apps.")

    # 7. output size against game size
    game = re.search(r"2K23 picture: (\d+)x(\d+) set", "\n".join(text))
    out = re.search(r"Present: .* buffers (\d+)x(\d+)", "\n".join(text))
    if game and out and int(game.group(2)) <= 540 and int(out.group(2)) >= 1080:
        say(f"output {out.group(1)}x{out.group(2)} for a {game.group(1)}x{game.group(2)} game picture: the last pass "
            f"enlarges to 1080p on the graphics chip; 720p is enough.")

    # 8. frame generation
    fg = [l for l in text if l.startswith("Frame generation: waits")]
    if fg:
        say(f"frame generation off: {fg[-1][len('Frame generation: '):]}")

    # 9. stalls
    worst = [float(m.group(1)) for l in text for m in [re.search(r"worst frame ([\d.]+) ms", l)] if m]
    if worst and max(worst) > 250:
        say(f"stalls: worst picture {max(worst):.0f} ms; {sum(1 for w in worst if w > 100)} windows had one over 100 ms.")

    print(f"{path}: {len(found)} findings")
    for n, what in enumerate(found, 1):
        print(f"{n:2}. {what}")


SPIN = re.compile(r'sched_yield\(|this_thread::yield\(|__builtin_ia32_pause|"yield"|\bRelax\(\)|\bPause\(\)|"wfe"|'
                  r'YieldProcessor|cpu_relax')
LOOP = re.compile(r'^\s*(while|for|do)\b')
SLEEPS = re.compile(r'sleep|futex|Wait\(|CondvarWait|\.wait|nanosleep|usleep|Rest\(|idle_yield|Nap')


def check_source(root):
    hits = []
    for folder, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d not in (".git", "third_party", "externals", "build", "tests", "out")]
        for name in files:
            if not name.endswith((".c", ".cc", ".cpp", ".h", ".hpp")):
                continue
            path = os.path.join(folder, name)
            lines = open(path, errors="replace").read().split("\n")
            for i, line in enumerate(lines):
                if SPIN.search(line) and not line.strip().startswith("//"):
                    near = lines[max(0, i - 6):i + 4]
                    if any(LOOP.search(l) for l in near[:7]) and not any(SLEEPS.search(l) for l in near):
                        hits.append(f"{os.path.relpath(path, root)}:{i + 1}: {line.strip()[:110]}")
    print(f"{root}: {len(hits)} loops that wait without sleeping")
    for h in hits:
        print("  " + h)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--source":
        check_source(sys.argv[2])
    elif len(sys.argv) >= 2:
        for p in sys.argv[1:]:
            check_log(p)
    else:
        print(__doc__)
