"""PEANUTS: vka_spv_member_arraystride and vka_spv_unused_fragdepth (engine/gfx/vk_android/vka_spv_guestfix.h), the guest Vulkan rewrites of DM_VK_GUEST_SPV_FIX
(Super Mario Sunshine's GameCube layer, peanuts-docs/reference/rendering.md "Invalid shader decorations from a game's own shader generator (guest Vulkan)").
Small fragment modules are built here and run through the C functions: a member's ArrayStride moves onto its array type (onto a new array type when the
type also serves elsewhere), an unwritten FragDepth output becomes Private and leaves the interface, a written one and a clean module are left alone.
spirv-val checks the results where it is on the PATH."""
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VKA = ROOT / 'engine/gfx/vk_android'

HARNESS = r'''
#include "vka_spv_guestfix.h"
#include <stdio.h>
int main(int argc, char **argv) {
    static uint32_t w[1 << 14]; FILE *f = fopen(argv[2], "rb"); size_t n = fread(w, 4, 1 << 14, f); fclose(f);
    size_t on = 0;
    uint32_t *o = argv[1][0] == 's' ? vka_spv_member_arraystride(w, n, &on) : vka_spv_unused_fragdepth(w, n, &on);
    printf("%d\n", o != NULL);
    if (o) { f = fopen(argv[3], "wb"); fwrite(o, 4, on, f); fclose(f); free(o); }
    return 0;
}
'''


def ins(op, *w): return [(1 + len(w)) << 16 | op, *w]


def name(s):
    b = s.encode() + b'\0' * (4 - len(s) % 4)
    return list(struct.unpack(f'<{len(b) // 4}I', b))


def header(bound, version=0x00010000): return [0x07230203, version, 0, bound, 0]


def stride_module(shared):
    """A fragment shader with a push constant block {int a[8] (member ArrayStride 4)} reading a[1]; shared: the int[8] type is also a Private variable's.
    ids: 1 main, 2 void, 3 fn, 4 int, 5 const 8, 6 int[8], 7 block, 8 ptr PushConstant block, 9 pc, 10 ptr PushConstant int, 11 const 0, 12 const 1,
    13 label, 14 chain, 15 load, 16 ptr Private int[8], 17 private var"""
    w = ins(17, 1) + ins(14, 0, 1) + ins(15, 4, 1, *name('main')) + ins(16, 1, 7)   # Shader, Logical GLSL450, Fragment main, OriginUpperLeft
    w += ins(71, 7, 2) + ins(72, 7, 0, 35, 0) + ins(72, 7, 0, 6, 4)                # Block, member Offset 0, member ArrayStride 4
    w += ins(19, 2) + ins(33, 3, 2) + ins(21, 4, 32, 1) + ins(43, 4, 5, 8) + ins(28, 6, 4, 5) + ins(30, 7, 6)
    w += ins(32, 8, 9, 7) + ins(32, 10, 9, 4) + ins(43, 4, 11, 0) + ins(43, 4, 12, 1)
    if shared: w += ins(32, 16, 6, 6) + ins(59, 16, 17, 6)
    w += ins(59, 8, 9, 9)                                                         # pc PushConstant
    w += ins(54, 2, 1, 0, 3) + ins(248, 13) + ins(65, 10, 14, 9, 11, 12) + ins(61, 4, 15, 14) + ins(253) + ins(56)
    return header(18) + w


def depth_module(written):
    """A fragment shader declaring gl_FragDepth (float Output, BuiltIn FragDepth); written: it stores 0.5 to it (with DepthReplacing).
    ids: 1 main, 2 void, 3 fn, 4 float, 5 ptr Output float, 6 depth, 7 label, 8 const 0.5"""
    w = ins(17, 1) + ins(14, 0, 1) + ins(15, 4, 1, *name('main'), 6) + ins(16, 1, 7)
    if written: w += ins(16, 1, 12)
    w += ins(71, 6, 11, 22)
    w += ins(19, 2) + ins(33, 3, 2) + ins(22, 4, 32) + ins(32, 5, 3, 4) + ins(43, 4, 8, 0x3f000000) + ins(59, 5, 6, 3)
    w += ins(54, 2, 1, 0, 3) + ins(248, 7) + (ins(62, 6, 8) if written else []) + ins(253) + ins(56)
    return header(9) + w


def instructions(w):
    i = 5
    while i < len(w):
        n = w[i] >> 16
        yield w[i] & 0xffff, w[i + 1:i + n]
        i += n


class GuestSpvFix(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which('cc') or shutil.which('clang') or shutil.which('gcc')
        if not cc: raise unittest.SkipTest('no C compiler')
        cls.tmp = Path(tempfile.mkdtemp())
        (cls.tmp / 'h.c').write_text(HARNESS)
        cls.exe = cls.tmp / 'fx'
        subprocess.run([cc, '-std=c11', '-O1', '-I', str(VKA), str(cls.tmp / 'h.c'), '-o', str(cls.exe)], check=True)

    def run_on(self, which, words, tag):
        src, out = self.tmp / f'{tag}.spv', self.tmp / f'{tag}.out.spv'
        src.write_bytes(struct.pack(f'<{len(words)}I', *words))
        r = subprocess.run([str(self.exe), which, str(src), str(out)], check=True, capture_output=True, text=True)
        if r.stdout.split() != ['1']: return None
        data = out.read_bytes()
        res = list(struct.unpack(f'<{len(data) // 4}I', data))
        val = shutil.which('spirv-val')
        if val: subprocess.run([val, '--target-env', 'vulkan1.1', str(out)], check=True)
        return res

    def test_member_stride_moved(self):
        out = self.run_on('s', stride_module(False), 'stride')
        ops = list(instructions(out))
        self.assertNotIn((72, [7, 0, 6, 4]), ops)          # the member decoration is gone
        self.assertIn((71, [6, 6, 4]), ops)                 # OpDecorate %int8 ArrayStride 4
        self.assertEqual(out[3], 18)                        # no new id
        self.assertIsNone(self.run_on('s', out, 'stride2'))  # nothing more to move

    def test_member_stride_shared_type_cloned(self):
        out = self.run_on('s', stride_module(True), 'shared')
        ops = list(instructions(out))
        self.assertEqual(out[3], 19)                        # one new id for the clone
        self.assertIn((28, [18, 4, 5]), ops)                # %18 = OpTypeArray %int %8
        self.assertIn((71, [18, 6, 4]), ops)                # the stride on the clone
        self.assertIn((30, [7, 18]), ops)                   # the block's member now the clone
        self.assertNotIn((71, [6, 6, 4]), ops)              # the Private variable's array keeps no stride

    def test_unwritten_fragdepth_private(self):
        out = self.run_on('d', depth_module(False), 'depth')
        ops = list(instructions(out))
        self.assertNotIn((71, [6, 11, 22]), ops)            # no BuiltIn FragDepth
        self.assertIn((32, [5, 6, 4]), ops)                 # the pointer type Private
        self.assertIn((59, [5, 6, 6]), ops)                 # the variable Private
        ep = [a for op, a in ops if op == 15][0]
        self.assertEqual(ep, [4, 1, *name('main')])         # and out of the entry point's interface (SPIR-V 1.0)

    def test_written_fragdepth_untouched(self):
        self.assertIsNone(self.run_on('d', depth_module(True), 'written'))

    def test_clean_modules_untouched(self):
        self.assertIsNone(self.run_on('s', depth_module(False), 'clean_s'))
        self.assertIsNone(self.run_on('d', stride_module(False), 'clean_d'))


if __name__ == '__main__':
    unittest.main()
