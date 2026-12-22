"""A small made-up PS4 program goes the whole way a game does: folder, conversion, start script
planning, loader, running code. Its title is one no patch profile knows, so this is the path every
game other than God of War III takes. (On a PC: without the GPU library and the phone's JIT.)"""
from paths import ROOT
import os
import platform
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from bionic_prepare_fixture import EXPORT, IMPORT, Module, write_game
from link_libc import encode_id
from prepare import nid
from test_bionic_common import CC, LEFT_OUT

MIB = 1024 * 1024
# start:  sub rsp, 0x28                      ; loaded at 0x400, imports at 0x1000
#         mov rax, fs:[0]
#         cmp dword [rax-28], 7              ; its own thread variable
#         jne fail
#         sceKernelGetDirectMemorySize() >> 20 == 5120, else fail
#         sceKernelCreateEventFlag(rsp, "ready", 0x21, 0, 0) == 0, else fail
#         sceKernelSetEventFlag([rsp], 4)
#         sceKernelPollEventFlag([rsp], 4, 2, rsp+8) == 0 and [rsp+8] == 4, else fail
#         notAFunction() == 0, else fail     ; nobody has it
#         notAFunction()
#         _exit(42)
# fail:   _exit(9)
PROGRAM = bytes.fromhex(
    '4883ec2864488b0425000000008378e407757eff15e70b000048c1e8143d00140000756d4889e7488d356e000000ba21'
    '00000031c94531c0ff15ca0b000085c0754f488b3c24be04000000ff15bf0b0000488b3c24be04000000ba0200000048'
    '8d4c2408ff15ae0b000085c0752348837c240804751bff15a40b000085c07511ff159a0b0000bf2a000000ff15970b00'
    '00bf09000000ff158c0b0000726561647900')
IMPORTS = ('sceKernelGetDirectMemorySize', 'sceKernelCreateEventFlag', 'sceKernelSetEventFlag',
           'sceKernelPollEventFlag', 'notAFunction', '_exit')


def program():
    m = Module({1: ('libc', 1), 2: ('libkernel', 1)}, {0: ('libc', 1), 1: ('libkernel', 1)},
               needed=['libkernel.prx', 'libc.prx'], tls=True, procparam=True)
    m.code[0xa0:0xa5] = b'\xe9' + struct.pack('<i', 0x400 - 0xa5)  # entry point: jmp 0x400
    m.code[0x400:0x400 + len(PROGRAM)] = PROGRAM
    struct.pack_into('<I', m.code, 0x1804, 7)  # thread variable at offset 4 of the 32-byte block
    # Process parameters: SDK 5.50, and 64 MiB of flexible memory.
    struct.pack_into('<QIIQ', m.code, 0x100, 0x50, 0x4942524f, 1, 0x05508021)
    struct.pack_into('<Q', m.code, 0x1a00, 0x38)
    struct.pack_into('<Q', m.code, 0x1a40, 64 * MIB)
    m.rela = [(0x140, 8, 0, 0x1a00), (0x1a10, 8, 0, 0x1a40)]
    for i, name in enumerate(IMPORTS):
        m.symbols.append((f'{nid(name)}#{encode_id(2)}#{encode_id(1)}', IMPORT, 0, 0, 0))
        m.plt.append((0x1000 + 8 * i, 7, i + 1, 0))
    return m


def library(returns=b'\x31\xc0\xc3'):
    m = Module({1: ('libc', 1)}, {0: ('libc', 1)}, init=0x50)
    m.code[0x50:0x50 + len(returns)] = returns  # module_start: xor eax, eax; ret
    m.code[0x300] = 0xc3
    m.symbols.append((nid('_init_env') + '#B#A', EXPORT, 1, 0x300, 1))
    return m


@unittest.skipUnless(CC and platform.machine() == 'x86_64' and platform.system() == 'Linux', 'needs a compiler for x86-64 Linux')
class UnknownGame(unittest.TestCase):
    def setUp(self):
        self.tool = ROOT / 'out/host/gow3-prepare'
        if not self.tool.is_file():
            self.skipTest('Build the host tool with tools/android/bionic/build_prepare.sh host')
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.probe = self.root / 'gow3-probe'
        sources = [str(p) for p in sorted((ROOT / 'src').glob('runtime*.c')) if p.stem not in LEFT_OUT]
        built = subprocess.run([CC, '-std=c11', '-O1', '-Wall', '-Wextra', '-pthread', '-no-pie', '-DWITH_PROBE', f'-I{ROOT}', f'-I{ROOT}/src',
                                str(ROOT / 'src/probe.c'), str(ROOT / 'tests/runtime_stubs.c'), *sources, '-lm', '-ldl',
                                '-o', str(self.probe)], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stderr)

    def run_tool(self, *args, **env):
        return subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=60,
                              env=dict(os.environ, PYTHONPATH=str(ROOT / 'scripts'), **env))

    def test_from_folder_to_running_code(self):
        game, out = write_game(self.root / 'game', program(), library(), library(),
                               params={'TITLE': 'Another Game', 'TITLE_ID': 'CUSA99999', 'APP_VER': '01.00'}), self.root / 'out'
        prepared = self.run_tool(self.tool, game, out)
        self.assertEqual(prepared.returncode, 0, prepared.stderr)
        self.assertIn('System libraries the game uses: libkernel.prx', prepared.stdout)

        config = self.root / 'gow3.ini'
        shutil.copy(ROOT / 'tools/android/config/gow3-default.ini', config)
        plan = self.run_tool(sys.executable, ROOT / 'scripts/launch_env.py', '--game', game, '--config', config,
                             '--state', out / 'graphics_state.json', '--shell', GOW3_ANDROID_PORT='1')
        self.assertEqual(plan.returncode, 0, plan.stderr)
        self.assertIn("export GOW3_PATCH_STATUS='unsupported-title'", plan.stdout)  # what run-bionic.sh looks for
        self.assertNotIn('GOW3_DMEM_MB', plan.stdout)
        patches = self.run_tool(sys.executable, ROOT / 'scripts/patches.py', '--out', out, '--game-dir', game)
        self.assertEqual(patches.returncode, 0, patches.stderr)

        def run(**env):
            return self.run_tool(self.probe, out / 'boot-linked.bin', '--cpu-only', '--content-profile', out / 'content.bin',
                                 '--patches', out / 'patches.bin', '--app0', game, '--user', self.root / 'user', **env)
        r = run(GOW3_DMEM_MB='0', GOW3_MISSING_IMPORTS='continue')
        self.assertEqual(r.returncode, 42, r.stdout + r.stderr)
        for line in ('this game gets 5120 MiB of direct and 64 MiB of flexible memory',
                     f'MISSING: {nid("notAFunction")}#libkernel', 'Imports: 1 missing',
                     f'MISSING CALL: {nid("notAFunction")}#libkernel'):
            self.assertIn(line, r.stdout)
        stopped = run(GOW3_DMEM_MB='0')  # as God of War III runs: the first missing function ends it
        self.assertEqual(stopped.returncode, 20, stopped.stdout + stopped.stderr)

    def test_start_script_treats_only_unknown_titles_that_way(self):
        script = (ROOT / 'tools/android/bionic/run-bionic.sh').read_text()
        start = script.index('export GOW3_DMEM_MB=${GOW3_DMEM_MB:-0}\n')
        part = script[start:script.index('\nfi\n', start) + 4] + 'echo "$GOW3_DMEM_MB ${GOW3_MISSING_IMPORTS:-stop}"'
        for status, dmem, expected in (('unsupported-title', '', '0 continue'), ('validated', '', '7104 stop'),
                                       ('validated', '9000', '9000 stop'), ('unsupported-app-version', '', '7104 stop')):
            with self.subTest(status=status, dmem=dmem):
                r = self.run_tool('sh', '-euc', part, GOW3_PATCH_STATUS=status, GOW3_DMEM_MB=dmem)
                self.assertEqual((r.returncode, r.stdout.strip()), (0, expected), r.stderr)


if __name__ == '__main__':
    unittest.main()
