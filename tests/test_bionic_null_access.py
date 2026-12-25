"""Reads through a missing object (src/null_access.h): every kind of ARM64 memory access, assembled by clang."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CASES = [
    ('ldr x3, [x4]', 'x3=0'), ('ldr x3, [x4, #0xb0]', 'x3=0'), ('ldr w3, [x4, #4]', 'x3=0'), ('ldrb w3, [x4]', 'x3=0'),
    ('ldrh w3, [x4, #2]', 'x3=0'), ('ldrsw x3, [x4]', 'x3=0'), ('ldrsb x3, [x4]', 'x3=0'), ('ldrsh w3, [x4]', 'x3=0'),
    ('ldr xzr, [x4]', ''), ('prfm pldl1keep, [x4]', ''), ('ldr x3, [x4, x5]', 'x3=0'), ('ldr w3, [x4, x5, lsl #2]', 'x3=0'),
    ('ldur x3, [x4, #-8]', 'x3=0'), ('ldr x3, [x4], #8', 'x3=0 x4+=8'), ('ldr x3, [x4, #-16]!', 'x3=0 x4+=-16'),
    ('ldrb w3, [x4], #1', 'x3=0 x4+=1'), ('str x3, [x4]', ''), ('str x3, [x4], #8', 'x4+=8'), ('strb wzr, [x4, #-1]!', 'x4+=-1'),
    ('stur w3, [x4, #-4]', ''), ('str x3, [x4, x5]', ''), ('ldr x3, [sp, #8]', 'x3=0'), ('str x3, [sp, #-16]!', 'x31+=-16'),
    ('ldr q7, [x4]', 'v7=0'), ('ldr s7, [x4]', 'v7=0'), ('ldr d7, [x4, #8]', 'v7=0'), ('ldur q7, [x4, #-16]', 'v7=0'),
    ('ldr q7, [x4, x5]', 'v7=0'), ('ldr q7, [x4], #16', 'v7=0 x4+=16'), ('str q7, [x4]', ''), ('str q7, [x4], #16', 'x4+=16'),
    ('ldp x3, x5, [x4, #16]', 'x3=0 x5=0'), ('ldp w3, w5, [x4], #8', 'x3=0 x5=0 x4+=8'), ('ldp x3, x5, [x4, #-16]!', 'x3=0 x5=0 x4+=-16'),
    ('ldpsw x3, x5, [x4]', 'x3=0 x5=0'), ('stp x3, x5, [x4], #16', 'x4+=16'), ('ldp q7, q8, [x4, #32]', 'v7=0 v8=0'),
    ('ldp q7, q8, [x4], #32', 'v7=0 v8=0 x4+=32'), ('stp q7, q8, [x4, #-32]!', 'x4+=-32'), ('ldnp q7, q8, [x4]', 'v7=0 v8=0'),
    ('ldar x3, [x4]', 'x3=0'), ('ldarb w3, [x4]', 'x3=0'), ('stlr x3, [x4]', ''), ('ldapr x3, [x4]', 'x3=0'),
    ('ldapur x3, [x4, #8]', 'x3=0'), ('ldapur w3, [x4, #8]', 'x3=0'), ('stlur x3, [x4, #8]', ''),
    ('ldaxr x3, [x4]', 'x3=0'), ('stlxr w6, x3, [x4]', 'x6=0'), ('ldxp x3, x5, [x4]', 'x3=0 x5=0'), ('stxp w6, x3, x5, [x4]', 'x6=0'),
    ('casal x6, x3, [x4]', 'x6=0'), ('casalb w6, w3, [x4]', 'x6=0'), ('caspal x6, x7, x2, x3, [x4]', 'x6=0 x7=0'),
    ('ldaddal x6, x3, [x4]', 'x3=0'), ('swpal w6, w3, [x4]', 'x3=0'), ('ldsetal x6, x3, [x4]', 'x3=0'), ('stadd x6, [x4]', ''),
    ('ld1 {v7.16b}, [x4]', 'v7=0'), ('ld1 {v7.16b, v8.16b}, [x4], #32', 'v7=0 v8=0 x4+=32'), ('ld4 {v7.4s, v8.4s, v9.4s, v10.4s}, [x4]', 'v7=0 v8=0 v9=0 v10=0'),
    ('st1 {v7.16b}, [x4], #16', 'x4+=16'), ('ld1r {v7.4s}, [x4]', 'v7=0'), ('ld1r {v7.2d}, [x4], #8', 'v7=0 x4+=8'),
    ('ld1 {v7.s}[2], [x4]', 'v7[2*4]=0'), ('ld1 {v7.d}[1], [x4]', 'v7[1*8]=0'), ('ld1 {v7.b}[13], [x4]', 'v7[13*1]=0'),
    ('ld1 {v7.h}[5], [x4], #2', 'v7[5*2]=0 x4+=2'), ('st1 {v7.s}[1], [x4], #4', 'x4+=4'), ('dc zva, x4', ''),
    ('add x3, x4, #8', 'unhandled'), ('b .+8', 'unhandled'), ('blr x3', 'unhandled'), ('fadd v1.4s, v2.4s, v3.4s', 'unhandled'), ('ret', 'unhandled'),
]


@unittest.skipUnless(shutil.which('clang') and shutil.which('gcc'), 'needs clang for the ARM64 instructions')
class NullAccess(unittest.TestCase):
    def test_every_kind_of_access(self):
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            (temp / 'a.s').write_text('.arch armv8.4-a\n' + ''.join(text + '\n' for text, _ in CASES))
            subprocess.run(['clang', '--target=aarch64-linux-gnu', '-c', str(temp / 'a.s'), '-o', str(temp / 'a.o')], check=True)
            data = (temp / 'a.o').read_bytes()
            offset = int.from_bytes(data[0x28:0x30], 'little')  # section headers of the ELF file
            size, count = int.from_bytes(data[0x3a:0x3c], 'little'), int.from_bytes(data[0x3c:0x3e], 'little')
            text = next(s for s in (data[offset + i * size:offset + (i + 1) * size] for i in range(count))
                        if int.from_bytes(s[8:16], 'little') & 4)  # the executable one
            start, length = int.from_bytes(text[0x18:0x20], 'little'), int.from_bytes(text[0x20:0x28], 'little')
            self.assertEqual(length, 4 * len(CASES))
            ops = [int.from_bytes(data[start + 4 * i:start + 4 * i + 4], 'little') for i in range(len(CASES))]
            subprocess.run(['gcc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT),
                            str(ROOT / 'tests/null_access_host.c'), '-o', str(temp / 'check')], check=True)
            r = subprocess.run([str(temp / 'check')], input=''.join(f'{op:08x} {want}\n' for op, (_, want) in zip(ops, CASES)),
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == '__main__':
    unittest.main()
