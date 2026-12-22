// PEANUTS: DM_VK_GUEST_SPV_FIX (default 1): two rewrites of invalid SPIR-V a game's own shader generator makes, applied by vka_guest.c as each module is made.
// PEANUTS: a fragment shader that declares the FragDepth built-in and never writes it. Super Mario Sunshine's GameCube layer (3D All-Stars) declares
// gl_FragDepth in almost every fragment shader it makes (354 of 525 fragment modules in a minute of Delfino Plaza, 2026-12-22) and writes it only in
// its clear shader. NVIDIA's driver keeps the rasterized depth; Qualcomm's driver on the AYN Odin 3 drew the sea over the land and showed what lies under
// the ground (a depth test that saw undefined depth). vka_spv_unused_fragdepth makes such a variable a Private one with no built-in, which is what the
// shader means: the module then writes no depth. Plain C on SPIR-V words, no driver calls (packer/tests/test_android_guest_spvfix.py).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// A copy of the module with an unwritten FragDepth output made Private (its length in *on), or NULL when the module has none or the change cannot be
// made safely (a word naming the variable or its pointer type anywhere it could be written or shared)
static uint32_t *vka_spv_unused_fragdepth(const uint32_t *w, size_t n, size_t *on) {
    if (!w || n < 5 || w[0] != 0x07230203) return NULL;
    uint32_t var = 0, ptr = 0; size_t dec_at = 0, var_at = 0, ptr_at = 0;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return NULL;
        if (op == 71 && len == 4 && w[i + 2] == 11 && w[i + 3] == 22) { var = w[i + 1]; dec_at = i; }   // OpDecorate %v BuiltIn FragDepth
        i += len;
    }
    if (!var) return NULL;
    for (size_t i = 5; i < n; i += w[i] >> 16)
        if ((w[i] & 0xffff) == 59 && (w[i] >> 16) >= 4 && w[i + 2] == var) { if (w[i + 3] != 3) return NULL; var_at = i; ptr = w[i + 1]; }   // OpVariable %ptr %v Output
    if (!var_at) return NULL;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (op == 32 && len >= 4 && w[i + 1] == ptr) { ptr_at = i; continue; }   // OpTypePointer %ptr Output %t
        if (i == var_at || i == dec_at || op == 5 || op == 6 || op == 15) continue;   // names say nothing; an interface list is rewritten below
        for (uint32_t k = 1; k < len; k++) if (w[i + k] == var || w[i + k] == ptr) return NULL;
    }
    if (!ptr_at) return NULL;
    int listed_privates = (w[1] >> 16 & 0xff) > 1 || (w[1] >> 8 & 0xff) >= 4;   // SPIR-V 1.4 and later list every global the entry point uses
    uint32_t *o = malloc(n * 4);
    if (!o) return NULL;
    memcpy(o, w, 5 * 4);
    size_t at = 5;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (i == dec_at) continue;                                                        // the BuiltIn decoration goes
        size_t start = at;
        if (op == 15 && !listed_privates) {   // before 1.4 an interface lists only Input and Output variables: the variable leaves it
            uint32_t k = 3;
            while (k < len) { uint32_t x = w[i + k++]; if (!(x & 0xff000000)) break; }   // the name: words up to the one that ends in a zero byte
            for (uint32_t j = 0; j < k; j++) o[at++] = w[i + j];
            for (uint32_t j = k; j < len; j++) if (w[i + j] != var) o[at++] = w[i + j];
            o[start] = (uint32_t)(at - start) << 16 | 15;
            continue;
        }
        memcpy(&o[at], &w[i], len * 4); at += len;
        if (i == ptr_at) o[start + 2] = 6;                                                // Private
        if (i == var_at) o[start + 3] = 6;
    }
    *on = at;
    return o;
}

// PEANUTS: ArrayStride put on a struct member instead of on the member's array type (OpMemberDecorate %s m ArrayStride x: invalid SPIR-V, spirv-val
// "ArrayStride cannot be applied to structure members"). Super Mario Sunshine's GameCube layer declares its push constant block so: an int[8] at offset 112
// with ArrayStride 4 on the member (258 of 300 fragment modules in Delfino Plaza, 2026-12-22); the shaders read its elements as texture coordinate scales
// for the indirect texture effects (heat haze, water). NVIDIA's driver reads them 4 bytes apart; an array with no stride of its own is read 16 apart
// elsewhere, and Turnip drew a magnified piece of the scene as a wall just ahead of Mario. vka_spv_member_arraystride moves the stride onto the array type
// (a new array type when the type serves elsewhere too) and drops the member decoration. A copy with its length in *on, or NULL when there is none.
static uint32_t *vka_spv_member_arraystride(const uint32_t *w, size_t n, size_t *on) {
    if (!w || n < 5 || w[0] != 0x07230203) return NULL;
    enum { MAXF = 16 };
    struct { size_t dec_at; uint32_t s, m, stride, arr, newid; } fix[MAXF]; int nf = 0;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return NULL;
        if (op == 72 && len == 5 && w[i + 3] == 6 && nf < MAXF) { fix[nf].dec_at = i; fix[nf].s = w[i + 1]; fix[nf].m = w[i + 2]; fix[nf].stride = w[i + 4]; fix[nf].arr = 0; fix[nf].newid = 0; nf++; }
        i += len;
    }
    if (!nf) return NULL;
    uint32_t bound = w[3];
    for (int f = 0; f < nf; f++) {
        for (size_t i = 5; i < n; i += w[i] >> 16)   // the member's type
            if ((w[i] & 0xffff) == 30 && w[i + 1] == fix[f].s && 2 + fix[f].m < (w[i] >> 16)) fix[f].arr = w[i + 2 + fix[f].m];
        int is_array = 0, has_stride = 0, uses = 0;
        for (size_t i = 5; i < n; i += w[i] >> 16) {
            uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
            if ((op == 28 || op == 29) && w[i + 1] == fix[f].arr) is_array = 1;                     // OpTypeArray, OpTypeRuntimeArray
            else if (op == 71 && len >= 4 && w[i + 1] == fix[f].arr && w[i + 2] == 6) has_stride = 1;
            else if (op != 5 && op != 6 && op != 71 && op != 72) for (uint32_t k = 1; k < len; k++) uses += w[i + k] == fix[f].arr;
        }
        if (!is_array || has_stride) { fix[f].arr = 0; continue; }   // only the decoration is dropped
        if (uses > 1) fix[f].newid = bound++;                         // the array type serves elsewhere: the struct gets its own copy
    }
    uint32_t *o = malloc((n + (size_t)nf * 8) * 4);
    if (!o) return NULL;
    memcpy(o, w, 5 * 4); o[3] = bound;
    size_t at = 5;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        int f, skip = 0;
        for (f = 0; f < nf; f++) if (i == fix[f].dec_at) {   // the member decoration becomes the array type's
            skip = 1;
            if (fix[f].arr) { o[at++] = 4u << 16 | 71; o[at++] = fix[f].newid ? fix[f].newid : fix[f].arr; o[at++] = 6; o[at++] = fix[f].stride; }
        }
        if (skip) continue;
        size_t start = at;
        memcpy(&o[at], &w[i], len * 4); at += len;
        for (f = 0; f < nf; f++) {
            if (!fix[f].newid) continue;
            if ((op == 28 || op == 29) && w[i + 1] == fix[f].arr) {   // the copy right after the original
                memcpy(&o[at], &w[i], len * 4); o[at + 1] = fix[f].newid; at += len;
            }
            if (op == 30 && w[i + 1] == fix[f].s) o[start + 2 + fix[f].m] = fix[f].newid;
        }
    }
    *on = at;
    return o;
}
