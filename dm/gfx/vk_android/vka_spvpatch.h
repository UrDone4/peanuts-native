// SPIR-V rewrites made by the replay at pipeline time (vka_spvpatch.c). Plain C, no Vulkan
#pragma once
#include <stddef.h>
#include <stdint.h>
// The vertex module w (nw words) with the vec4 float Input variables at the locations of umask retyped as uvec4 and those of smask as ivec4, every load of them bit-cast back
// to float: the shader then sees the integer register bits Maxwell's fetch gives an integer format. A malloc'd copy (*out_nw words), or NULL with the reason in err.
// PEANUTS: bit VKA_VIN_CVT + n of either mask: location n (also in the low bits) is converted to float instead (an integer read as float, fetched as integers)
#define VKA_VIN_CVT 16
uint32_t *vka_spv_vin_retype(const uint32_t *w, size_t nw, uint32_t umask, uint32_t smask, size_t *out_nw, char *err, size_t errn);
// Subgroup operations and built-ins rewritten as subgroups of one invocation, for a stage the device runs none in (vka_spvpatch.c). A malloc'd copy (*out_nw words,
// *changed = 1), NULL with err empty when the module has none, NULL with the reason in err when it cannot be rewritten
uint32_t *vka_spv_subgroup_single(const uint32_t *w, size_t nw, size_t *out_nw, int *changed, char *err, size_t errn);
// 1 when module w (nw words) decorates BuiltIn SubgroupId or NumSubgroups: it addresses whole subgroups, which vka_spv_subgroup_single leaves as the device has them
int vka_spv_subgroup_rows(const uint32_t *w, size_t nw);
// A geometry shader's memory writes, counted (the return; -1 with err on failure) and, with out and a count above 0, the module with each of them made only by the run of
// the shader that first claims its primitive in the storage buffer at set 0 binding (zeroed for each draw, a word per primitive), malloc'd (*out_nw words): vka_spvpatch.c
int vka_spv_gs_claim(const uint32_t *w, size_t nw, uint32_t binding, uint32_t **out, size_t *out_nw, char *err, size_t errn);
// A pixel shader's float colour outputs at the locations of umask / smask as unsigned / signed integers of their bits (each store bit-cast), for integer attachments: malloc'd
// (*out_nw words), NULL with the reason in err (vka_spvpatch.c)
uint32_t *vka_spv_fout_retype(const uint32_t *w, size_t nw, uint32_t umask, uint32_t smask, size_t *out_nw, char *err, size_t errn);
// A compute-like module's specialization constants made plain constants, SpecId spec_id taking value, when it reads a subgroup lane built-in (Qualcomm's driver reads the
// lane as 0 in such a module that has any specialization constant): malloc'd (*out_nw words), NULL when there is nothing to do or it cannot (vka_spvpatch.c)
uint32_t *vka_spv_spec_freeze(const uint32_t *w, size_t nw, uint32_t spec_id, uint32_t value, size_t *out_nw);
// The module's float storage images of unknown format at set 0 bindings base + n (n in umask / smask) as images of uint / int sampled type, each read and written texel
// bit-cast, for integer textures bound to them (a formatted surface access moves register bits the texture's format reads): malloc'd (*out_nw words), NULL with the reason in err
uint32_t *vka_spv_img_retype(const uint32_t *w, size_t nw, uint32_t base, uint64_t umask, uint64_t smask, size_t *out_nw, char *err, size_t errn);
// PEANUTS: the module's integer storage images at set 0 bindings base + n (n in fmask) as float images of unknown format, for float textures bound to them: each read gives the
// shader the bits a Switch surface access does (raw R32G32 on RGBA16F, h4mask, or R32 on RG16F, h2mask: the texel's halves packed; else the floats bit-cast), writes the
// other way: malloc'd (*out_nw words), NULL with the reason in err (vka_spvpatch.c)
uint32_t *vka_spv_img_floatize(const uint32_t *w, size_t nw, uint32_t base, uint64_t fmask, uint64_t h4mask, uint64_t h2mask, size_t *out_nw, char *err, size_t errn);
// An instanced variant of a vertex or pixel shader: reads of the uniform block at `binding` moved by a per-instance offset (a uint vertex input at `loc`, passed flat to
// the pixel shader), malloc'd (*out_nw words), NULL with the reason in err (vka_spvpatch.c)
uint32_t *vka_spv_instance(const uint32_t *w, size_t nw, uint32_t binding, uint32_t loc, size_t *out_nw, char *err, size_t errn);
// A geometry shader with outputs added for the pixel shader's inputs it does not write, each copied from the vertex shader's output at the same location for the vertex
// emitted (or null when the vertex shader has none): the passthrough copies a shader translated alone lacks (vka_spvpatch.c). A malloc'd copy (*out_nw words; *copied /
// *nulled the locations added); NULL with err empty when the pixel shader reads nothing more, NULL with the reason in err when it cannot be made
uint32_t *vka_spv_gs_link(const uint32_t *gw, size_t gn, const uint32_t *vw, size_t vn, const uint32_t *fw, size_t fn, uint32_t *copied, uint32_t *nulled, size_t *out_nw, char *err, size_t errn);
// A geometry shader that may emit nothing for a primitive made to emit one degenerate primitive instead (Adreno's binning pass; vka_spvpatch.c). NULL with err empty: nothing to do
uint32_t *vka_spv_gs_fill(const uint32_t *w, size_t nw, size_t *out_nw, char *err, size_t errn);
// A pixel shader's colour outputs: the components each location's stores can write (bit c of comp[loc]), for the colour write mask: 0, or -1 when the module is not read
int vka_spv_fout_comps(const uint32_t *w, size_t nw, uint8_t comp[8]);
// Texture-use feedback for the texture pool (vka_spvpatch.c vka_spv_pool_fb): before each read of the pool (a one-index access chain into the sampled-image array at set
// `set` binding `tex_binding`) the module sets bit (id & 31) of word id >> 5 of a storage buffer at set `fb_set` binding `fb_binding`, id the index's low 20 bits: an atomic
// OR when a load finds the bit clear. flags: VKA_PFB_VTX_STORES (the device has vertexPipelineStoresAndAtomics: vertex, tessellation and geometry modules may take it),
// VKA_PFB_EARLY (a pixel shader whose tests can give the same result early gets EarlyFragmentTests: its stores would otherwise move its depth test after shading).
// alpha_spec: the SpecId of the alpha test's function (DMSH_VK_SPEC_ALPHA_FUNC). A malloc'd copy (*out_nw words; *sites the reads given code; *early 0 no mode added,
// 1 added and right for every pipeline without alpha to coverage, 2 added and right only with the alpha test off too); NULL with err empty when the module reads no pool,
// NULL with the reason in err when it cannot take the code (the module is then used as it is: its pool reads report nothing)
enum { VKA_PFB_VTX_STORES = 1, VKA_PFB_EARLY = 2 };
uint32_t *vka_spv_pool_fb(const uint32_t *w, size_t nw, uint32_t set, uint32_t tex_binding, uint32_t fb_set, uint32_t fb_binding, unsigned flags, uint32_t alpha_spec, size_t *out_nw, int *sites, int *early, char *err, size_t errn);
// A pixel shader's user inputs moved to other locations, or made constant, for another earlier stage than its own (vka_spvpatch.c vka_spv_input_remap): the input at location
// L < 16 moves to nibble L of map, or with nibble 0xf becomes a Private (0, 0, 0, 1). A malloc'd copy (*out_nw words; *moved / *consts the original locations of each kind);
// NULL with err empty when nothing changes, NULL with the reason in err when it cannot be made
uint32_t *vka_spv_input_remap(const uint32_t *w, size_t nw, uint64_t map, size_t *out_nw, uint32_t *moved, uint32_t *consts, char *err, size_t errn);
// PEANUTS begin: arrays of sampled images over a table of handles in a uniform buffer, read through the texture pool instead (vka_spvpatch.c vka_spv_table_pool): per table
// its array's set 0 binding, the uniform buffer's set 0 binding and the byte offset of the table's entry 0 in it. The array's variable becomes one sampler; each read
// loads entry k's handle from the buffer and takes its texture ID's element of the pool's sampled images (set pool_set, binding pool_binding, IDs clamped to max_id).
// A malloc'd copy (*out_nw words; *sites the element loads rewritten); NULL with err empty when the module reads none of the arrays, NULL with the reason in err when it
// cannot be rewritten
// sampler_binding: 0 keeps the fixed sampler; otherwise read each handle's sampler ID through this binding of pool_set.
typedef struct { uint32_t binding, ubo_binding, off, sampler_binding; } vka_tabpool;
uint32_t *vka_spv_table_pool(const uint32_t *w, size_t nw, const vka_tabpool *t, int nt, uint32_t pool_set, uint32_t pool_binding, uint32_t max_id, size_t *out_nw, int *sites, char *err, size_t errn);
// PEANUTS end

// PEANUTS(upstream-candidate): preserve the rounding of arithmetic feeding a translated FragDepth store. NULL if no decorations are needed.
uint32_t *vka_spv_precise_depth(const uint32_t *words, size_t count, size_t *out_count);

// PEANUTS begin: a pixel shader's warp shuffles inside a quad (the translator's ShuffleXor helper with index 1, 2 or 3, or its Shuffle helper, under a mask that keeps
// every source lane in its quad) made quad swaps and broadcasts, which keep helper invocations (vka_spvpatch.c vka_spv_quad_shfl). A malloc'd copy (*out_nw words; *sites
// the calls replaced); NULL with err empty when there is none, NULL with the reason in err when it cannot be rewritten
uint32_t *vka_spv_quad_shfl(const uint32_t *w, size_t nw, size_t *out_nw, int *sites, char *err, size_t errn);
// Compute shaders with NOSLOT 32-element storage image arrays (cp_i*_cb0_40000000_) whose index loads a handle from a constant byte offset of a UBO_PTR buffer:
// each distinct (array binding, UBO slot, byte offset) becomes a scalar storage image variable at a dedicated Set 0 binding (vka_spvpatch.c vka_spv_cs_img_ubo).
typedef struct {
    uint32_t binding;     // Set 0 binding of the scalar storage image variable
    uint32_t orig_bind;   // Set 0 binding of the replaced NOSLOT storage image array
    int16_t ubo_reg;      // UBO slot (from UBO_PTR binding's reg)
    uint16_t ubo_off;     // byte offset into that UBO
    uint8_t writes;       // 1 when the loaded image is passed to OpImageWrite or OpImageTexelPointer
} vka_csimg_site;
uint32_t *vka_spv_cs_img_ubo(const uint32_t *w, size_t nw,
                             const uint32_t *ubo_ptr_binds, const int16_t *ubo_ptr_regs, int n_uboptr,
                             uint32_t c0_binding,
                             const uint32_t *noslot_binds, int n_noslot,
                             uint64_t used_bind_mask,
                             vka_csimg_site *sites, int max_sites, int *nsites,
                             size_t *out_nw, char *err, size_t errn);
// Multi-target global-memory helpers that bounds-check a non-c0 uniform-buffer pointer (SBUF_UBO) using Cbuf(slot, off+2) as a buffer size before falling back to GMEM_MAP:
// game UBOs carry raw 64-bit pointers without a size word, so the following UBO word falsely matches addresses in other pools and reads out of bounds (returning 0) instead of
// reaching GMEM_MAP. Bypass those checks so the helper goes directly to its GMEM_MAP fallback. NULL with err empty when nothing matches.
uint32_t *vka_spv_gmem_bypass(const uint32_t *w, size_t nw, uint32_t base_binding, uint64_t cbuf_mask, uint64_t sbuf_ubo_mask, uint32_t gmem_binding, size_t *out_nw, int *sites, char *err, size_t errn);
// PEANUTS end

// PEANUTS begin: the word indexes of the ids instruction in (len words, in[0] its opcode word) names, by the operand layouts of the SPIR-V grammar
// (vka_spv_operands.h): pos (room for len) gets each one but the result id, *res the result id's index and *rtype the result type's (0: none). 1 when the layout
// read the instruction; 0 when its opcode is not in the table or its words do not fit the layout: pos then has every word from 1 on (any may be an id)
int vka_spv_ids(const uint32_t *in, size_t len, uint32_t *pos, size_t *npos, size_t *res, size_t *rtype);
// A module whose 64-bit integers only carry physical storage buffer addresses (the translator's uvec2 -> OpBitcast to a 64-bit integer -> OpConvertUToPtr) made
// without them, for a device without shaderInt64 (vka_spvpatch.c): each such OpConvertUToPtr becomes an OpBitcast of the uvec2 to the pointer, and the 64-bit
// bit-casts, the 64-bit integer type, their names and decorations and the Int64 capability go. A malloc'd copy (lo->nwords words; lo->lowered the conversions
// rewritten); NULL with lo->why empty when the module declares no Int64; NULL with the reason in lo->why when a 64-bit integer is used any other way (nothing
// is rewritten then)
typedef struct { size_t nwords; int lowered; char why[160]; } vka_addr64_res;
uint32_t *vka_spv_lower_addr64(vka_addr64_res *lo, const uint32_t *spv, size_t nspv);
// Whether every module made goes through vka_spv_lower_addr64: sw the DM_VK_I64_ADDR_LOWER value (-1 unset, 0 off, else on), has_int64 the device's shaderInt64
static inline int vka_spv_addr64_wanted(int sw, int has_int64) { return sw < 0 ? !has_int64 : sw != 0; }
// PEANUTS end
// PEANUTS begin: a guest module's reads of descriptor arrays (uniform or storage buffers, images, samplers) through an index that is not a constant, decorated NonUniform
// (vka_spvpatch.c vka_spv_nonuniform): NVIDIA's driver reads such an index per invocation without the decoration, Adreno drivers take one for a whole wave unless it is
// there (Super Mario Galaxy's skinned models: each vertex's matrix block chosen by its matrix index). The chains into the arrays, chains and copies of them and the image
// and sampler descriptors loaded through them get the decoration, with the capabilities and SPV_EXT_descriptor_indexing. *caps: bit 0 uniform buffers, 1 storage
// buffers, 2 sampled images and samplers, 3 storage images among the arrays decorated. A malloc'd copy (*out_nw words, *sites the chains into an array decorated);
// NULL with err empty when there is nothing to decorate, NULL with the reason in err when the module cannot be read
uint32_t *vka_spv_nonuniform(const uint32_t *w, size_t nw, size_t *out_nw, int *sites, unsigned *caps, char *err, size_t errn);
// PEANUTS end
