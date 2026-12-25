"""The whole way of code that is translated ahead of time, with a made-up program (guest.c): converted like a game, translated by the
compiler of the app, run by cpu/aot on an ARM64 computer (.github/workflows/aot-check.yml).
  check.py build <folder> [--compiler <bb-recomp> --bundle <folder>]    on a PC; also writes what the compiler of the app needs
  check.py run <folder>                                                 on ARM64
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(HERE.parent), str(ROOT / 'scripts')]
HOST = ('aotTestSay', 'aotTestWithCallback', 'memcpy')
EH_FRAME = 0x6474e550
EXPECTED = {1: 385, 2: 0, 3: 0, 4: 1, 5: 1, 6: 0, 20: 7, 30: 31, 31: 77, 32: 55, 33: 123, 34: 121, 35: 2001, 36: 143, 37: 15, 38: 12213,
            **dict(zip(range(10, 18), (7, 14, -4, 11, 9, 1, 5, 100)))}


def run(*args, **kwargs):
    print('+', *args, flush=True)
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def build(folder, compiler, bundle):
    from bionic_prepare_fixture import IMPORT, Module, write_game
    from link_libc import encode_id
    from prepare import nid
    from test_bionic_unknown_game import library
    folder.mkdir(parents=True, exist_ok=True)
    run('clang', '-target', 'x86_64-linux-gnu', '-std=gnu11', '-O2', '-mavx', '-fPIC', '-ffreestanding', '-fno-math-errno', '-fno-stack-protector',
        '-fasynchronous-unwind-tables', '-Wall', '-Wextra', '-Werror', '-c', HERE / 'guest.c', '-o', folder / 'guest.o')
    run('ld', '-T', HERE / 'guest.ld', '-shared', '-Bsymbolic', '--eh-frame-hdr', '-e', 'start', '-o', folder / 'guest.elf', folder / 'guest.o')
    run('objcopy', '-O', 'binary', '--only-section=.text', '--only-section=.rodata', '--only-section=.eh_frame_hdr', '--only-section=.eh_frame',
        '--only-section=.data', folder / 'guest.elf', folder / 'guest.bin')
    symbols = {line.split()[2]: int(line.split()[0], 16) for line in
               subprocess.run(['nm', folder / 'guest.elf'], check=True, capture_output=True, text=True).stdout.splitlines()}
    sections = {}
    for line in subprocess.run(['readelf', '-SW', folder / 'guest.elf'], check=True, capture_output=True, text=True).stdout.splitlines():
        parts = line.replace('[ ', '[').split()
        if len(parts) > 5 and parts[1].startswith('.'):
            sections[parts[1]] = int(parts[3], 16), int(parts[5], 16)
    assert not sections.get('.rela.dyn', (0, 0))[1], 'the program needs relocations'
    code = (folder / 'guest.bin').read_bytes()
    m = Module({1: ('libc', 1), 2: ('libkernel', 1)}, {0: ('libc', 1), 1: ('libkernel', 1)}, needed=['libkernel.prx', 'libc.prx'],
               tls=True, procparam=True)
    m.code[0x400:0x400 + len(code)] = code
    assert len(m.code) == 0x2000, 'too large'
    m.code[0xa0:0xa5] = b'\xe9' + struct.pack('<i', symbols['start'] - 0xa5)
    struct.pack_into('<QIIQ', m.code, 0x100, 0x50, 0x4942524f, 1, 0x05508021)
    at, size = sections['.eh_frame_hdr']
    m.extra_ph = [(EH_FRAME, 4, 0x1000 + at, at, size, size, 4)]
    for i, name in enumerate(HOST):
        m.symbols.append((f'{nid(name)}#{encode_id(2)}#{encode_id(1)}', IMPORT, 0, 0, 0))
        m.plt.append((symbols['host'] + 8 * i, 7, i + 1, 0))
    modules = []
    for _ in range(2):
        other = library()
        other.code[0x700:0x70c] = struct.pack('<4BiI', 1, 0x1b, 3, 0x3b, 0, 0)  # .eh_frame_hdr without functions
        other.extra_ph = [(EH_FRAME, 4, 0x1700, 0x700, 12, 12, 4)]
        modules.append(other)
    shutil.rmtree(folder / 'game', ignore_errors=True)
    game = write_game(folder / 'game', m, *modules, params={'TITLE': 'Another Game', 'TITLE_ID': 'CUSA99999', 'APP_VER': '01.00'})
    run(ROOT / 'out/host/gow3-prepare', game, folder / 'out')
    # number_a -> number_b in "mov eax,[rip+number_a]", as the fixes redirect the clock of the game.
    site = symbols['site_patched'] + 2
    catalog = folder / 'catalog.txt'
    catalog.write_text(
        'group redirect\n'
        f"w {site:x} {struct.pack('<i', symbols['number_b'] - site - 4).hex()}\n"
        f"hook {symbols['site_hooked']:x} 3 regs resume={symbols['resume_hooked']:x}\n"
        f"hook {symbols['site_returned']:x} 3 regs\n"
        f"hook {symbols['started']:x} 4 regs resume={symbols['resume_started']:x}\n"
        f"hook {symbols['site_continued']:x} 6 regs\n"
        f"hook {symbols['site_calling']:x} 4 regs resume={symbols['resume_calling']:x}\n")
    (folder / 'places.txt').write_text(''.join(f'{name} {symbols[name]}\n' for name in (
        'site_hooked', 'resume_hooked', 'site_returned', 'started', 'resume_started', 'site_continued', 'site_calling', 'resume_calling',
        'twice', 'host')) + f"patch {site}\npatched_to {symbols['number_b'] - site - 4}\n")
    image = (folder / 'out/boot-linked.bin').read_bytes()
    assert image[:8] == b'G3PROBE5'
    if compiler:
        cpu = folder / 'cpuinfo'
        cpu.write_text('Features\t: fp asimd crc32 atomics fphp asimdhp asimdrdm lrcpc flagm ilrcpc uscat\n' * 2)
        out, misses = folder / 'native', folder / 'misses.log'
        misses.unlink(missing_ok=True)
        command = [sys.executable, ROOT / 'scripts/native_code.py', '--boot', folder / 'out/boot-linked.bin', '--game', game, '--compiler', compiler,
                   '--bundle', bundle, '--catalog', catalog, '--misses', misses, '--out', out, '--cpuinfo', cpu]
        first = run(*command, capture_output=True, text=True)
        print(first.stderr)
        print((out / 'compile.txt').read_text())
        library = Path(first.stdout.strip())
        again = run(*command, capture_output=True, text=True)
        assert 'AOT: ready' in again.stderr and 'translated in' not in again.stderr and again.stdout == first.stdout, again.stderr
        # A place inside a function that the first library had no entry for: it is added, and the same place twice turns this way off.
        log = f"miss +{symbols['resume_calling'] + 4:#x} kind=jump thread=game tid=1 rsp=0x0 backtrace=\n"
        misses.write_text(log)
        more = run(*command, capture_output=True, text=True)
        print(more.stderr)
        assert '1 missing places are added' in more.stderr and not misses.exists()
        misses.write_text(log)
        off = subprocess.run([str(a) for a in command], capture_output=True, text=True)
        assert off.returncode == 4 and 'stays missing' in off.stderr, off.stderr
        misses.unlink()
        shutil.copy2(library, folder / 'libaot.so')


def check(folder):
    lib = folder / 'lib'
    lib.mkdir(exist_ok=True)
    flags = ['-O2', '-g', '-Wall', '-Wextra', '-Werror', '-fno-strict-aliasing', '-fPIC', '-pthread', f'-I{ROOT}/src', f'-I{ROOT}/cpu/aot']
    run('g++', '-std=c++20', *flags, '-shared', '-Wl,-soname,libbbcpu.so', ROOT / 'cpu/aot/guest_cpu_aot.cpp', ROOT / 'cpu/aot/guest_cpu_native.cpp',
        ROOT / 'cpu/host_call_arm64.S', '-ldl', '-o', lib / 'libbbcpu.so')
    run('g++', '-std=c++20', *flags, HERE / 'host.cpp', '-L', lib, '-lbbcpu', '-Wl,-rpath,$ORIGIN/lib', '-o', folder / 'host')
    # Android's libm.so: the functions of the library here under Android's version name.
    table = subprocess.run(['readelf', '--dyn-syms', '-W', folder / 'libaot.so'], check=True, capture_output=True, text=True).stdout
    names = sorted({line.split()[7].split('@')[0] for line in table.splitlines() if '@LIBC' in line})
    source = ['#include <dlfcn.h>', f'void *aot_real[{len(names) + 1}];', 'static const char *const names[]={' + ','.join(f'"{n}"' for n in names) + ',0};',
              '__attribute__((constructor)) static void find(void) { void *m=dlopen("libm.so.6",RTLD_NOW); for (int i=0;names[i];++i) { aot_real[i]=dlsym(m,names[i]); if (!aot_real[i]) aot_real[i]=dlsym(RTLD_NEXT,names[i]); } }']
    source += [f'__asm__(".globl {n}\\n.type {n},%function\\n{n}: adrp x16,:got:aot_real\\n ldr x16,[x16,:got_lo12:aot_real]\\n ldr x16,[x16,{8 * i}]\\n br x16\\n");'
               for i, n in enumerate(names)]
    (folder / 'libm.c').write_text('#define _GNU_SOURCE\n' + '\n'.join(source) + '\n')
    (folder / 'libm.map').write_text('LIBC { global: *; };\n')
    run('gcc', '-O1', '-w', '-fPIC', '-fno-builtin', '-shared', '-Wl,-soname,libm.so', f"-Wl,--version-script={folder / 'libm.map'}", folder / 'libm.c', '-ldl',
        '-o', lib / 'libm.so')
    result = subprocess.run([folder / 'host', folder / 'out/boot-linked.bin', folder / 'places.txt'], text=True, capture_output=True, timeout=60,
                            env=dict(os.environ, BB_AOT=str(folder / 'libaot.so'), LD_LIBRARY_PATH=str(lib), BB_AOT_MISS_LOG=str(folder / 'misses.log'),
                                     BB_AOT_TRACE='1'))
    print(result.stdout, result.stderr, sep='\n')
    said = {int(a): int(b) for a, b in (line.split()[1:] for line in result.stdout.splitlines() if line.startswith('say '))}
    wrong = {k: (said.get(k), v) for k, v in EXPECTED.items() if said.get(k) != v}
    assert not wrong and result.returncode == 0, f'(got, expected) {wrong}, exit {result.returncode}'
    print('PASS: translated ahead of time')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('what', choices=('build', 'run'))
    parser.add_argument('folder', type=Path)
    parser.add_argument('--compiler', type=Path)
    parser.add_argument('--bundle', type=Path)
    args = parser.parse_args()
    if args.what == 'build':
        build(args.folder.resolve(), args.compiler, args.bundle)
    else:
        check(args.folder.resolve())
