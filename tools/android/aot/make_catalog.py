#!/usr/bin/env python3
"""The places of WWE 2K23 where src/runtime_wwe2k23.c looks at or changes the running game, for the compiler that translates the game's
code ahead of time on the phone: such code can only be hooked and changed where it was built for it. Written from the numbers in that
source, so that both always agree. Holds addresses and our own four-byte distances, nothing of the game.
usage: make_catalog.py [<file>]
"""
import re
import struct
import sys
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[3] / 'src/runtime_wwe2k23.c'
# (place, bytes, where the hook goes on; none: behind the place, with the code of the game itself)
HOOKS = [
    ('LOOP', 'LOOP_NEXT-LOOP', ['LOOP_NEXT']),
    ('UNPACKED', '5', ['UNPACKED_NEXT']),
    ('READER_CALL', '5', ['READER_WELL', 'READER_FAILED']),
    ('READER_RETURN', '2', ['READER_WELL', 'READER_FAILED']),
    ('SITE', 'SITE_SIZE', ['COPY', 'DEFAULTS']),
    ('MUSCLE_ORIGIN', '7', ['MUSCLE_ORIGIN_NEXT']),
    ('MUSCLE_MOVE', '3', ['MUSCLE_MOVE+3']),
    ('VIDEO_OPENED', '3', ['VIDEO_OPENED+3', 'VIDEO_WAIT', 'VIDEO_EVENT']),
    ('ROPE_NEXT', '10', ['ROPE_COUNT_NEXT', 'ROPE_OBJECT', 'ROPE_DONE']),
    ('ROPE_COUNT', '6', ['ROPE_COUNT_NEXT']),
    ('BONES', '7', ['BONES_NEXT']),
    ('SIZE_STORE', '6', []),
    ('TAKE_SIZE', '7', ['TAKE_SIZE+7']),
    ('CHANGE_SIZE', '6', ['CHANGE_SIZE+6']),
    ('SET_MATERIALS', '4', ['SET_MATERIALS+4']),
    ('SET_SECOND', '4', ['SET_SECOND+4']),
    ('CHUNK', '6', ['CHUNK_LOW', 'CHUNK_HIGH', 'MODEL_RETURN']),
]


def numbers(source):
    """The #defines and the enum constants of the source that are numbers."""
    found = {}
    without = re.sub(r'/\*.*?\*/', '', source, flags=re.S)
    items = re.findall(r'^#define (\w+) +(\S+)', without, re.M)
    for body in re.findall(r'\benum \{(.*?)\};', without, re.S):
        items += re.findall(r'(\w+)=([^,}]+)', body)
    for _ in range(3):  # constants may use others
        for name, text in items:
            value = number(text, found)
            if value is not None:
                found.setdefault(name, value)
    return found


def number(text, known):
    total, rest = 0, re.sub(r'\s', '', text)
    if not re.fullmatch(r'[+-]?\w+([+-]\w+)*', rest):
        return None
    for sign, word in re.findall(r'([+-]?)(\w+)', rest):
        if re.fullmatch(r'(0x[0-9a-fA-F]+|\d+)[uU]?', word):
            value = int(word.rstrip('uU'), 0)
        elif word in known:
            value = known[word]
        else:
            return None
        total += -value if sign == '-' else value
    return total


def make(source):
    known = numbers(source)
    lines = ['# Made by tools/android/aot/make_catalog.py from src/runtime_wwe2k23.c.', 'group our-clock']
    readers = re.search(r'readers\[\]=\{(.*?)\n\};', source, re.S)[1]
    for at, op, _, to in re.findall(r'\{(0x\w+),(\d+),(\w+),(\w+),"', readers):
        address = int(at, 16) + int(op)
        lines.append(f"w {address:x} {struct.pack('<i', known[to] - address - 4).hex()}")
    for place, size, resumes in HOOKS:
        line = f'hook {number(place, known):x} {number(size, known)} regs'
        if resumes:
            line += ' resume=' + ','.join(f'{number(r, known):x}' for r in resumes)
        lines.append(line)
    return '\n'.join(lines) + '\n'


if __name__ == '__main__':
    text = make(SOURCE.read_text())
    if len(sys.argv) > 1:
        Path(sys.argv[1]).write_text(text)
    else:
        sys.stdout.write(text)
