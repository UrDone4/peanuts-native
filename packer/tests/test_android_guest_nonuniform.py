"""PEANUTS: vka_spv_nonuniform (engine/gfx/vk_android/vka_spvpatch.c), the guest Vulkan rewrite that decorates reads of descriptor arrays through an index that is
not a constant NonUniform (Super Mario Galaxy's matrix blocks on Adreno, peanuts-docs/reference/rendering.md "Descriptor arrays read by a non-uniform index").
A small vertex module is built here and run through the C function: the chain with the loaded index is decorated, the one with constant indices is not, the
capabilities and the extension are added once, and the rewritten module has nothing more to decorate. spirv-val checks it where it is on the PATH."""
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VKA = ROOT / 'engine/gfx/vk_android'

HARNESS = r'''
#include "vka_spvpatch.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    static uint32_t w[1 << 14]; FILE *f = fopen(argv[1], "rb"); size_t n = fread(w, 4, 1 << 14, f); fclose(f);
    size_t on = 0; int sites = 0; unsigned caps = 0; char err[200];
    uint32_t *o = vka_spv_nonuniform(w, n, &on, &sites, &caps, err, sizeof err);
    printf("%d %u %d\n", sites, caps, o != NULL);
    if (o) { f = fopen(argv[2], "wb"); fwrite(o, 4, on, f); fclose(f); free(o); }
    if (err[0]) fprintf(stderr, "%s\n", err);
    return 0;
}
'''


def ins(op, *w): return [(1 + len(w)) << 16 | op, *w]


def module():
    """A vertex shader reading pm[idx].r and pm[0].r, pm an array of 4 uniform blocks; ids: 1 main, 2 void, 3 fn, 4 u32, 5 f32, 6 vec4, 7 block, 8 const 4,
    9 array, 10 ptr Uniform array, 11 ptr Uniform vec4, 12 ptr Input u32, 13 const 0, 14 pm, 15 idx, 16 label, 17 index, 18 chain (dynamic), 19 load, 20 chain (constant), 21 load"""
    w = ins(17, 1)                                     # OpCapability Shader
    w += ins(14, 0, 1)                                 # OpMemoryModel Logical GLSL450
    w += ins(15, 0, 1, *struct.unpack('<2I', b'main\0\0\0\0'), 15)   # OpEntryPoint Vertex %1 "main" %15
    w += ins(71, 7, 2)                                 # OpDecorate %7 Block
    w += ins(72, 7, 0, 35, 0)                          # OpMemberDecorate %7 0 Offset 0
    w += ins(71, 14, 34, 0) + ins(71, 14, 33, 0)       # DescriptorSet 0, Binding 0
    w += ins(71, 15, 30, 0)                            # Location 0
    w += ins(19, 2) + ins(33, 3, 2) + ins(21, 4, 32, 0) + ins(22, 5, 32) + ins(23, 6, 5, 4) + ins(30, 7, 6)
    w += ins(43, 4, 8, 4) + ins(28, 9, 7, 8) + ins(32, 10, 2, 9) + ins(32, 11, 2, 6) + ins(32, 12, 1, 4) + ins(43, 4, 13, 0)
    w += ins(59, 10, 14, 2) + ins(59, 12, 15, 1)       # OpVariable: pm Uniform, idx Input
    w += ins(54, 2, 1, 0, 3) + ins(248, 16)            # OpFunction, OpLabel
    w += ins(61, 4, 17, 15)                            # %17 = OpLoad %u32 %idx
    w += ins(65, 11, 18, 14, 17, 13)                   # %18 = OpAccessChain %pm %17 %0
    w += ins(61, 6, 19, 18)
    w += ins(65, 11, 20, 14, 13, 13)                   # %20 = OpAccessChain %pm %0 %0
    w += ins(61, 6, 21, 20)
    w += ins(253) + ins(56)                            # OpReturn, OpFunctionEnd
    return [0x07230203, 0x00010000, 0, 22, 0] + w


def instructions(w):
    i = 5
    while i < len(w):
        n = w[i] >> 16
        yield w[i] & 0xffff, w[i + 1:i + n]
        i += n


class GuestNonUniform(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which('cc') or shutil.which('clang') or shutil.which('gcc')
        if not cc: raise unittest.SkipTest('no C compiler')
        cls.tmp = Path(tempfile.mkdtemp())
        (cls.tmp / 'h.c').write_text(HARNESS)
        cls.exe = cls.tmp / 'nu'
        subprocess.run([cc, '-std=c11', '-O1', '-I', str(VKA), str(cls.tmp / 'h.c'), str(VKA / 'vka_spvpatch.c'), '-o', str(cls.exe)], check=True)

    def run_on(self, words, name):
        src, out = self.tmp / f'{name}.spv', self.tmp / f'{name}.out.spv'
        src.write_bytes(struct.pack(f'<{len(words)}I', *words))
        r = subprocess.run([str(self.exe), str(src), str(out)], check=True, capture_output=True, text=True)
        sites, caps, changed = map(int, r.stdout.split())
        data = out.read_bytes() if changed else b''
        return sites, caps, list(struct.unpack(f'<{len(data) // 4}I', data)) if data else None

    def test_dynamic_index_decorated(self):
        sites, caps, out = self.run_on(module(), 'v')
        self.assertEqual((sites, caps), (1, 1))   # one chain into the array, uniform buffers
        ops = list(instructions(out))
        self.assertIn((71, [18, 5300]), ops)                       # the chain with the loaded index: NonUniform
        self.assertNotIn((71, [20, 5300]), ops)                    # constant indices: left alone
        caps_out = [a[0] for op, a in ops if op == 17]
        self.assertEqual(sorted(caps_out), [1, 5301, 5306])        # Shader, ShaderNonUniform, UniformBufferArrayNonUniformIndexing
        exts = [struct.pack(f'<{len(a)}I', *a).rstrip(b'\0').decode() for op, a in ops if op == 10]
        self.assertEqual(exts, ['SPV_EXT_descriptor_indexing'])
        self.assertEqual(self.run_on(out, 'again')[2], None)      # nothing more to decorate
        val = shutil.which('spirv-val')
        if val:
            p = self.tmp / 'v.out.spv'
            subprocess.run([val, '--target-env', 'vulkan1.1', str(p)], check=True)

    def test_constant_only_untouched(self):
        w = module()
        w[w.index((6 << 16) | 65, 5) + 4] = 13   # the first chain's index made the constant 0
        sites, caps, out = self.run_on(w, 'c')
        self.assertEqual((sites, out), (0, None))


if __name__ == '__main__':
    unittest.main()
