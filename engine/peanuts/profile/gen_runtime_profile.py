#!/usr/bin/env python3
# generates the generic host's runtime profile data from games/game.py's own header() output - never from game.tsv directly, so this stays
# coupled only to header()'s public text contract, not to game.py's internal variable names (which churn, found in review:
# upstream added DM_GAME_* macros 56->62 across 73 commits). games/game.py is upstream and must not be edited for this (PEANUTS.md rule 4).
#
# Usage: gen_runtime_profile.py profile <title id> <out.bin>   (one title's dm_game_profile_t, binary, packed - see profile_rt.h)
#        gen_runtime_profile.py profile-modules <title id> <out.bin> <mod1,mod2,...>
#                                                          (same, with the MODULES/NMOD macros replaced by the given list - a modded variant build
#                                                          whose mods add a module past game.tsv's own row, packer/pack_android.py --modules; the
#                                                          generic host reads this file instead of the title's shipped asset when it sits beside the
#                                                          pack as profile.bin, dev.peanuts.build.GenericProfile.envLines(Context,String,File))
#        gen_runtime_profile.py seed <title id> <out.bin>      (the title's vk_prewarm.bin, copied verbatim; empty file when it has none)
#        gen_runtime_profile.py schema-stamp <out.c>           (the schema version this script's field tables imply, as a small .c; compiled once into the generic host)
#        gen_runtime_profile.py schema                          (prints the schema version, for scripts)
#        gen_runtime_profile.py c-regions --write | --check
#                                                          (regenerates / verifies the marked regions in profile_rt.h (the dm_game_profile_t fields), game_profile_generic.h
#                                                          (the scalar #defines) and test/dump_const.c + test/dump_runtime.c (the scalar print lines) from SCALAR and
#                                                          LAYOUT below: these tables are the single source for those four files. Adding a simple scalar key = the
#                                                          key in game.py, one SCALAR row and one LAYOUT row here (appended at the end), then `c-regions --write`)
#        gen_runtime_profile.py check-all                        (every games/* profile: the build guard - fails if header() emits a macro this script
#                                                                  does not know, so an upstream addition is never silently wrong; see
#                                                                  scripts/check-runtime-profile.sh, which also builds and runs the equivalence test)
import re, struct, sys, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent.parent / 'games'))
import game as gamepy   # games/game.py: upstream, read-only (header(), load(), all_games())

# --- Known fields -----------------------------------------------------------------------------------------------------------------------------------
# SCALAR: macro name -> (struct field, kind). kind is 'str' (quoted C string literal), 'int' (decimal or 0x…/…ull integer). These map 1:1 onto a
# dm_game_profile_t field and need no call-site edit: game_profile_generic.h defines each as "(g_profile.field)".
SCALAR = {
    'ID': ('id', 'str'), 'NAME': ('name', 'str'), 'PROGRAM_ID': ('program_id', 'int'), 'NMOD': ('nmod', 'int'),
    'ROMFS_MARKER': ('romfs_marker', 'str'), 'MEM_RESERVE': ('mem_reserve', 'int'), 'MEM_ALIAS': ('mem_alias', 'int'),
    'MEM_STACK': ('mem_stack', 'int'), 'APP_POOL': ('app_pool', 'int'), 'MEM_USED': ('mem_used', 'int'), 'SYS_RESOURCE': ('sys_resource', 'int'),
    'ARGS': ('args', 'str'), 'ENV': ('env', 'str'), 'FASTBOOT_ENV': ('fastboot_env', 'str'), 'DEVTOOLS': ('devtools', 'str'),
    'MEM_MAP_LIMIT': ('mem_map_limit', 'int'), 'STDALLOC_CAP': ('stdalloc_cap', 'int'), 'PRESENT_DISPLAY': ('present_display', 'int'),
    'CORE_PREEMPT': ('core_preempt', 'int'), 'ALLOC_BIG_ALIGN': ('alloc_big_align', 'int'), 'FPS_TARGET': ('fps_target', 'int'),
    'FPS_HOLD': ('fps_hold', 'int'), 'FPS_LIMIT': ('fps_limit', 'int'), 'UE_TEXTURE_POOL': ('ue_texture_pool', 'int'),
    'UE_FPS_CVAR': ('ue_fps_cvar', 'str'), 'PRESENT_SNAP': ('present_snap', 'int'), 'PSO_MTL4': ('pso_mtl4', 'int'),
    'ENC_THREAD': ('enc_thread', 'int'), 'PAD_LAYOUT': ('pad_layout', 'int'), 'OPMODE': ('opmode', 'int'), 'PERF_BOOST': ('perf_boost', 'int'),
    'TEX_FLUSH_UPLOAD': ('tex_flush_upload', 'int'), 'SHADER_KEY_SKIP_OFF': ('shader_key_skip_off', 'int'),
    'SHADER_KEY_SKIP_LEN': ('shader_key_skip_len', 'int'), 'RENDER_COND': ('render_cond', 'int'), 'TEX_DIRTY_UPLOAD': ('tex_dirty_upload', 'int'),
    'TEX_SOFT': ('tex_soft', 'int'), 'GPU_TS_SEGMENT': ('gpu_ts_segment', 'int'),
    'VCONV_RANGE': ('vconv_range', 'int'),
    'ROMFS_SUBST': ('romfs_subst', 'str'), 'NWINDOW_FN': ('nwindow_fn', 'int'), 'NSUBGROUP_ONE_LANE': ('nsubgroup_one_lane', 'int'),
    'NMESH_VEGETATION_CUT': ('nmesh_vegetation_cut', 'int'), 'NMESH_PREPASS_CUT': ('nmesh_prepass_cut', 'int'), 'NFPS_STEPS': ('nfps_steps', 'int'),
    'NDRS_CTL': ('ndrs_ctl', 'int'), 'PUSH_DESC_QCOM_OLD_OFF': ('push_desc_qcom_old_off', 'int'),
    'AVC_LOW_LATENCY': ('avc_low_latency', 'int'),   # movie_avc_android.c (game.tsv avc_low_latency)
    'MOVIE_NV12_COLORSPACE': ('movie_nv12_colorspace', 'int'),   # hle_movie.c (game.tsv movie_nv12_colorspace)
    'SB_GW': ('sb_gw', 'int'),   # vka_draw.c stage_writes (game.tsv sb_gw)
    'IMAGE_RAW32': ('image_raw32', 'int'),   # vka_tex_desc.c id_view (game.tsv image_raw32)
    'TBUF_COPY_OFF': ('tbuf_copy_off', 'int'),   # vka_draw.c tbuf_view (game.tsv tbuf_copy)
    'SPARSE_PLAIN_ALL': ('sparse_plain_all', 'int'),   # vka_tex.c storage_mode / vka_tex_sync.c vka_tex_mirror_mip (game.tsv sparse_plain_all)
    'BASELINE': ('baseline', 'int'),   # vka_ctl.c gate_default (game.tsv baseline, the default-gate epoch the game was checked at)
    'ADDRESS_SPACE': ('address_space', 'int'),   # hle_svc.c mem_init_once, guest_layout.h (game.tsv address_space, the NPDM's address space type)
    'IKB_APPEAR_DELAY': ('ikb_appear_delay', 'int'),   # hle_swkbd.c h_ikb_Appear (game.tsv ikb_appear_delay)
    'IKB_WORD_GUARD': ('ikb_word_guard', 'int'),   # hle_swkbd.c h_ikb_UnsetWords (game.tsv ikb_word_guard)
    'AUDIO_CLOCK_OWN': ('audio_clock_own', 'int'),   # peanuts.c peanuts_tick, the audio follower (game.tsv audio_clock own)
    'DEPTH_MODE': ('depth_mode', 'int'),   # vka_pso.c pcl_open (game.tsv depth_mode: 0 not set, 1 gl, 2 zero)
    'MEM_FILEBACK': ('mem_fileback', 'int'),   # vka_mem.c fb_kinds (game.tsv mem_fileback)
    'POOL_GIVEBACK_ASYNC': ('pool_giveback_async', 'int'),   # vka_mem.c giveback_async (game.tsv pool_giveback)
    'NCENTROID_INPUT': ('ncentroid_input', 'int'),   # vka_shader.c centroid_input (game.tsv centroid_input: two words a row)
    'ND16_PASS_END': ('nd16_pass_end', 'int'),   # vka_draw.c d16_pass_end (game.tsv d16_pass_end)
    'GUEST_MIN_IMAGES': ('guest_min_images', 'int'),   # PEANUTS: vka_guest.c surface caps (game.tsv guest_min_images)
}
# PRESENCE: macros header() emits only when the game.tsv key is set (optional; absent means "the host decides some other way", e.g. by SDK version).
PRESENCE = {}   # none today: the NVN API version (once device_api) follows the game's SDK for every game (nvn_device.c nvn_api)
# ARRAY: macros used upstream only as a `static const T x[] = DM_GAME_FOO;` initializer - the ten sites game_profile_generic.h leaves undefined
# on purpose (see its header comment). Each needs its own literal parser (the C-literal shapes are fixed by game.py, checked against game.py's own
# tests by check-all below) and a fixed-capacity encoder matching profile_rt.h.
ARRAY_NAMES = {'MODULES', 'DISPLAY_VERSIONS', 'WINDOW_FN', 'SUBGROUP_ONE_LANE', 'MESH_VEGETATION_CUT', 'MESH_PREPASS_CUT', 'FPS_STEPS', 'DRS_CTL',
               'CENTROID_INPUT', 'D16_PASS_END'}

KNOWN = set(SCALAR) | set(PRESENCE) | ARRAY_NAMES
FIELD_MACRO = {f: m for m, (f, _) in SCALAR.items()}   # struct field -> macro name

# Found in review: the schema must cover the *layout* (field order, sizes, capacities), not only the known-macro-name set - a same-size field
# reorder or type-width change keeps every macro name the same and would otherwise pass unnoticed. LAYOUT is the source of profile_rt.h's dm_game_profile_t
# field list (c-regions --write generates the struct from it), in its exact declared order, as (field name, C type) pairs: both this hash and DM_PROFILE_LAYOUT_SIZE (schema_stamp, from the real encoder
# output) feed into the schema, and profile_rt.c's _Static_assert(sizeof(dm_game_profile_t) == DM_PROFILE_LAYOUT_SIZE, ...) catches the struct drifting
# from this list even when a profile.bin built from an old or new layout happens to be the same total size.
LAYOUT = [
    ('magic', 'u32'), ('schema', 'u32'), ('id', 'char[32]'), ('name', 'char[128]'), ('romfs_marker', 'char[192]'), ('program_id', 'u64'),
    ('mem_reserve', 'u64'), ('mem_alias', 'u64'), ('mem_stack', 'u64'), ('app_pool', 'u64'), ('mem_used', 'u64'), ('sys_resource', 'u64'), ('stdalloc_cap', 'u64'),
    ('args', 'char[256]'), ('env', 'char[256]'), ('fastboot_env', 'char[256]'), ('devtools', 'char[256]'), ('romfs_subst', 'char[512]'),
    ('mem_map_limit', 'u32'), ('present_display', 'u32'), ('core_preempt', 'u32'), ('alloc_big_align', 'u32'), ('fps_target', 'u32'), ('fps_hold', 'u32'), ('fps_limit', 'u32'),
    ('ue_texture_pool', 'u32'), ('ue_fps_cvar', 'char[32]'), ('present_snap', 'u32'), ('pso_mtl4', 'u32'), ('enc_thread', 'u32'),
    ('pad_layout', 'u32'), ('opmode', 'u32'), ('perf_boost', 'u32'), ('tex_flush_upload', 'u32'), ('shader_key_skip_off', 'u64'), ('shader_key_skip_len', 'u64'),
    ('render_cond', 'u32'), ('tex_dirty_upload', 'u32'), ('tex_soft', 'u32'), ('gpu_ts_segment', 'u32'),
    ('vconv_range', 'u32'),
    ('nmod', 'u32'), ('modules', f"char[{8}][32]"), ('ndisplay_versions', 'u32'), ('display_versions', 'row[16]:char[48]+char[16]'),
    ('nwindow_fn', 'u32'), ('window_fn', 'row[8]:char[48]+u64+u64+u32+u32'), ('nsubgroup_one_lane', 'u32'), ('subgroup_one_lane', 'u64[16]'),
    ('nmesh_vegetation_cut', 'u32'), ('mesh_vegetation_cut', 'u64[128]'), ('nmesh_prepass_cut', 'u32'), ('mesh_prepass_cut', 'row[64]:u64x4'),
    ('nfps_steps', 'u32'), ('fps_steps', 'row[8]:char[48]+u64+u32+u32+u32+u64[3]'), ('ndrs_ctl', 'u32'), ('drs_ctl', 'row[8]:char[48]+u64x4'),
    ('push_desc_qcom_old_off', 'u32'),
    ('avc_low_latency', 'u32'),
    ('movie_nv12_colorspace', 'u32'),
    ('sb_gw', 'u32'),
    ('image_raw32', 'u32'),
    ('tbuf_copy_off', 'u32'),
    ('sparse_plain_all', 'u32'),
    ('baseline', 'u32'),
    ('address_space', 'u32'),
    ('ikb_appear_delay', 'u32'),
    ('ikb_word_guard', 'u32'),
    ('audio_clock_own', 'u32'),
    ('depth_mode', 'u32'),
    ('mem_fileback', 'u32'),
    ('pool_giveback_async', 'u32'),
    ('ncentroid_input', 'u32'), ('centroid_input', 'u64[16]'),
    ('nd16_pass_end', 'u32'), ('d16_pass_end', 'u64[8]'),
    ('guest_min_images', 'u32'),   # PEANUTS
]


def schema_version():
    # A hash of the known macro set (names only) plus the layout list above (names, types, orders, capacities): bumps whenever either changes, so a
    # profile.bin built by an old or differently-shaped generator is refused by this host (or vice versa) instead of being silently misread.
    text = ','.join(sorted(KNOWN)) + '|' + '|'.join(f'{n}:{t}' for n, t in LAYOUT)
    return zlib.crc32(text.encode()) & 0xffffffff


def layout_size():
    """The fixed total byte size dm_game_profile_t must have - independent of any one title's data (every field is fixed-capacity), computed by
    actually building one profile with the real Packer-based encoder, so it can never drift from what profile.bin files actually contain."""
    games = gamepy.all_games()
    if not games: sys.exit('gen_runtime_profile.py: no profiles under games to size the layout from')
    return len(build_profile_bytes(games[0]))


# --- header() text parsing ---------------------------------------------------------------------------------------------------------------------------
DEFINE_RE = re.compile(r'^#define\s+DM_GAME_([A-Z0-9_]+)\s*(.*)$')


def split_top(s):   # top-level comma-separated items of "a, {b, c}, d" (no outer braces expected)
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch == '{': depth += 1
        elif ch == '}': depth -= 1
        if ch == ',' and depth == 0: out.append(cur.strip()); cur = ''
        else: cur += ch
    if cur.strip(): out.append(cur.strip())
    return out


def unbrace(s):   # "{...}" -> "...", raises if s isn't braced
    s = s.strip()
    assert s.startswith('{') and s.endswith('}'), s
    return s[1:-1]


def unq(s):   # '"a\\"b"' -> 'a"b'
    s = s.strip()
    assert s.startswith('"') and s.endswith('"'), s
    return s[1:-1].replace('\\"', '"').replace('\\\\', '\\')


def as_int(s):   # "0x10ull" / "0x10" / "10" -> int
    s = s.strip().rstrip('uUlL')
    return int(s, 0)


def parse_defines(header_text):
    """{macro name: raw RHS text}, in header() order"""
    out = {}
    for line in header_text.splitlines():
        m = DEFINE_RE.match(line)
        if m: out[m[1]] = m[2].strip()
    return out


# --- array parsers: raw RHS text -> python value ------------------------------------------------------------------------------------------------------
def parse_modules(rhs): return [unq(x) for x in split_top(unbrace(rhs))] if rhs.strip() else []


def parse_display_versions(rhs):
    # Unlike WINDOW_FN/DRS_CTL, game.py's header() does not wrap this one in an outer brace (game.py:96 `vers`, :287): the RHS is a bare
    # top-level comma list of already-braced {build, display} rows, or empty text when the profile has no main builds.
    rhs = rhs.strip()
    if not rhs: return []
    return [tuple(unq(x) for x in split_top(unbrace(row))) for row in split_top(rhs)]


def parse_window_fn(rhs, n):
    if n == 0: return []
    rows = split_top(unbrace(rhs))
    out = []
    for row in rows[:n]:
        p = split_top(unbrace(row))
        out.append((unq(p[0]), as_int(p[1]), as_int(p[2]), as_int(p[3]), as_int(p[4])))
    return out


def parse_flat_u64(rhs, n):
    if n == 0: return []
    return [as_int(x) for x in split_top(unbrace(rhs))][:n]


def parse_mesh_prepass_cut(rhs, n):
    if n == 0: return []
    out = []
    for row in split_top(unbrace(rhs))[:n]:
        p = split_top(unbrace(row))
        out.append((as_int(p[0]), as_int(p[1]), as_int(p[2]), as_int(p[3])))
    return out


def parse_fps_steps(rhs, n):
    if n == 0: return []
    out = []
    for row in split_top(unbrace(rhs))[:n]:
        p = split_top(unbrace(row))
        offs = [as_int(x) for x in split_top(unbrace(p[5]))] if as_int(p[4]) else []
        out.append((unq(p[0]), as_int(p[1]), as_int(p[2]), as_int(p[3]), offs))
    return out


def parse_drs_ctl(rhs, n):
    if n == 0: return []
    out = []
    for row in split_top(unbrace(rhs))[:n]:
        p = split_top(unbrace(row))
        out.append((unq(p[0]), as_int(p[1]), as_int(p[2]), as_int(p[3]), as_int(p[4])))
    return out


# --- binary encoding: natural C struct alignment, not packed (found in review: #pragma pack(1) let call sites take a typed pointer into an
# unaligned uint64_t field, UB even though AArch64 tolerates the actual load). Packer mirrors the C compiler's own layout rules (each field aligned to its
# own size, a struct's size rounded up to its own largest member alignment, so an array of structs has uniform stride) - the one thing that must stay in
# step with profile_rt.h's field order by hand; DM_PROFILE_LAYOUT_SIZE (schema_stamp) and the _Static_assert in profile_rt.c catch the two drifting apart.
CAPS = dict(modules=8, display_versions=16, window_fn=8, subgroup_one_lane=16, mesh_vegetation_cut=128, mesh_prepass_cut=64, fps_steps=8, drs_ctl=8)


def pad(s, n):
    b = s.encode('utf-8')
    if len(b) >= n: sys.exit(f'profile: {s!r} does not fit in {n} bytes (raise the cap in profile_rt.h)')
    return b + b'\0' * (n - len(b))


class Packer:
    """Builds one struct's bytes with natural C alignment. u32/u64 align themselves; raw() is a char[] (byte-aligned); sub() splices in an already-
    packed nested value (e.g. one array row, or a whole array of them) at its own alignment. finish() rounds the total size up to the struct's own
    alignment (the largest alignment any field used), exactly as a C compiler pads a struct's size so arrays of it have uniform stride."""
    def __init__(self): self.buf = bytearray(); self.align = 1

    def _align(self, a):
        self.align = max(self.align, a)
        self.buf += b'\0' * ((-len(self.buf)) % a)

    def u32(self, v): self._align(4); self.buf += struct.pack('<I', v & 0xffffffff)
    def u64(self, v): self._align(8); self.buf += struct.pack('<Q', v & 0xffffffffffffffff)
    def raw(self, s, n): self._align(1); self.buf += pad(s, n)
    def sub(self, b, a): self._align(a); self.buf += b

    def finish(self):
        self.buf += b'\0' * ((-len(self.buf)) % self.align)
        return bytes(self.buf), self.align


def row_display_version(b, v):
    p = Packer(); p.raw(b, 48); p.raw(v, 16); return p.finish()


def row_window_fn(build, wfn, hfn, w, h):
    p = Packer(); p.raw(build, 48); p.u64(wfn); p.u64(hfn); p.u32(w); p.u32(h); return p.finish()


def row_mesh_prepass_cut(prepass, colour, mapv, has):
    p = Packer()
    for v in (prepass, colour, mapv, has): p.u64(v)
    return p.finish()


def row_fps_steps(build, ptr_off, mode, count, offs):
    p = Packer(); p.raw(build, 48); p.u64(ptr_off); p.u32(mode); p.u32(count); p.u32(len(offs))
    offs3 = (list(offs) + [0, 0, 0])[:3]
    sub = Packer(); [sub.u64(o) for o in offs3]; b, a = sub.finish()
    p.sub(b, a)
    return p.finish()


def row_drs_ctl(build, params, pick, budget, preset):
    p = Packer(); p.raw(build, 48)
    for v in (params, pick, budget, preset): p.u64(v)
    return p.finish()


def pack_rows(rows, cap, zero_row):
    """cap already-built (bytes, alignment) rows into one (bytes, alignment); slots past len(rows) get zero_row (a (bytes, alignment) of the same row
    type with every field 0/"", built even when there are zero real rows - a title's count alone must not change this table's per-row size/alignment)."""
    p = Packer()
    for i in range(cap):
        b, a = rows[i] if i < len(rows) else zero_row
        p.sub(b, a)
    return p.finish()


MOD_MEMORY_KEYS = {'mem_reserve': 'MEM_RESERVE', 'mem_alias': 'MEM_ALIAS', 'app_pool': 'APP_POOL'}


def mod_memory(title_id):
    """{macro: value text} from mod_memory.tsv for this title: rows `<title ID> <key> <value>`, key one of MOD_MEMORY_KEYS, '#' comments"""
    out = {}
    f = HERE / 'mod_memory.tsv'
    if not f.is_file(): return out
    for line in f.read_text().splitlines():
        cells = line.split('#', 1)[0].split()
        if len(cells) != 3 or cells[0].upper() != str(title_id).upper(): continue
        if cells[1] not in MOD_MEMORY_KEYS: sys.exit(f'gen_runtime_profile.py: mod_memory.tsv: {cells[1]} is not one of {sorted(MOD_MEMORY_KEYS)}')
        try: as_int(cells[2])   # a number, or this stops here
        except ValueError: sys.exit(f'gen_runtime_profile.py: mod_memory.tsv: {cells[0]} {cells[1]}: {cells[2]} is not a number')
        out[MOD_MEMORY_KEYS[cells[1]]] = cells[2]
    return out


def build_profile_bytes(g, modules_override=None):
    """modules_override: a modded variant build's own module list (packer/pack_android.py --modules, dev.peanuts.build.ModBuild.Plan.modules),
    replacing game.tsv's MODULES/NMOD for this one profile.bin; None (the normal path) uses header()'s own values, byte for byte as before."""
    d = parse_defines(gamepy.header(g))
    unknown = set(d) - KNOWN
    if unknown: sys.exit(f'gen_runtime_profile.py: {g.id}: game.py header() emits unknown macro(s) {sorted(unknown)} - add them to SCALAR/PRESENCE/ARRAY_NAMES '
                         f'(and a converted call site if they are an ARRAY one) before trusting a generic build')
    missing = {n for n in SCALAR if n not in d}
    if missing: sys.exit(f'gen_runtime_profile.py: {g.id}: header() did not emit expected scalar macro(s) {sorted(missing)} (game.py changed shape?)')

    # A modded variant's memory (mod_memory.tsv beside this file): a mod's larger files can need more of the application pool than the game's profile gives the
    # game itself, and the profile's own numbers stay as tested for the game without mods (its memory lies where it did)
    if modules_override is not None:
        for key, value in mod_memory(g.id).items(): d[key] = value

    def val(name): return d[name]

    nmod_count = len(modules_override) if modules_override is not None else as_int(val('NMOD'))
    for cnt, cap, label in ((nmod_count, CAPS['modules'], 'modules'), (len(parse_display_versions(val('DISPLAY_VERSIONS'))), CAPS['display_versions'], 'display_versions'),
                            (as_int(val('NWINDOW_FN')), CAPS['window_fn'], 'window_fn'), (as_int(val('NSUBGROUP_ONE_LANE')), CAPS['subgroup_one_lane'], 'subgroup_one_lane'),
                            (as_int(val('NMESH_VEGETATION_CUT')), CAPS['mesh_vegetation_cut'], 'mesh_vegetation_cut'),
                            (as_int(val('NMESH_PREPASS_CUT')), CAPS['mesh_prepass_cut'], 'mesh_prepass_cut'), (as_int(val('NFPS_STEPS')), CAPS['fps_steps'], 'fps_steps'),
                            (as_int(val('NDRS_CTL')), CAPS['drs_ctl'], 'drs_ctl')):
        if cnt > cap: sys.exit(f"gen_runtime_profile.py: {g.id}: {label} has {cnt} rows, past this script's fixed capacity {cap} (raise CAPS['{label}'] and the matching cap in profile_rt.h)")

    p = Packer()
    p.u32(0x504e5052); p.u32(schema_version())
    p.raw(unq(val('ID')), 32); p.raw(unq(val('NAME')), 128); p.raw(unq(val('ROMFS_MARKER')), 192)
    p.u64(as_int(val('PROGRAM_ID')))
    for n in ('MEM_RESERVE', 'MEM_ALIAS', 'MEM_STACK', 'APP_POOL', 'MEM_USED', 'SYS_RESOURCE', 'STDALLOC_CAP'): p.u64(as_int(val(n)))
    p.raw(unq(val('ARGS')), 256); p.raw(unq(val('ENV')), 256); p.raw(unq(val('FASTBOOT_ENV')), 256); p.raw(unq(val('DEVTOOLS')), 256); p.raw(unq(val('ROMFS_SUBST')), 512)
    p.u32(as_int(val('MEM_MAP_LIMIT')))
    for n in ('PRESENT_DISPLAY', 'CORE_PREEMPT', 'ALLOC_BIG_ALIGN', 'FPS_TARGET', 'FPS_HOLD', 'FPS_LIMIT'): p.u32(as_int(val(n)))
    p.u32(as_int(val('UE_TEXTURE_POOL'))); p.raw(unq(val('UE_FPS_CVAR')), 32)
    for n in ('PRESENT_SNAP', 'PSO_MTL4', 'ENC_THREAD', 'PAD_LAYOUT', 'OPMODE', 'PERF_BOOST', 'TEX_FLUSH_UPLOAD'): p.u32(as_int(val(n)))
    p.u64(as_int(val('SHADER_KEY_SKIP_OFF'))); p.u64(as_int(val('SHADER_KEY_SKIP_LEN')))
    for n in ('RENDER_COND', 'TEX_DIRTY_UPLOAD', 'TEX_SOFT', 'GPU_TS_SEGMENT', 'VCONV_RANGE'): p.u32(as_int(val(n)))

    if modules_override is not None: nmod, mods = len(modules_override), list(modules_override)
    else: nmod = as_int(val('NMOD')); mods = parse_modules(val('MODULES'))
    p.u32(nmod)
    rows = Packer()
    for i in range(CAPS['modules']): rows.raw(mods[i] if i < len(mods) else '', 32)
    b, a = rows.finish(); p.sub(b, a)

    dv = parse_display_versions(val('DISPLAY_VERSIONS'))
    p.u32(len(dv))
    zdv = row_display_version('', '')
    b, a = pack_rows([row_display_version(b_, v_) for b_, v_ in dv], CAPS['display_versions'], zdv); p.sub(b, a)

    nwfn = as_int(val('NWINDOW_FN')); wfn = parse_window_fn(val('WINDOW_FN'), nwfn)
    p.u32(nwfn)
    zwfn = row_window_fn('', 0, 0, 0, 0)
    b, a = pack_rows([row_window_fn(*r) for r in wfn], CAPS['window_fn'], zwfn); p.sub(b, a)

    nsol = as_int(val('NSUBGROUP_ONE_LANE')); sol = parse_flat_u64(val('SUBGROUP_ONE_LANE'), nsol)
    p.u32(nsol)
    rows = Packer()
    for i in range(CAPS['subgroup_one_lane']): rows.u64(sol[i] if i < len(sol) else 0)
    b, a = rows.finish(); p.sub(b, a)

    nveg = as_int(val('NMESH_VEGETATION_CUT')); veg = parse_flat_u64(val('MESH_VEGETATION_CUT'), nveg)
    p.u32(nveg)
    rows = Packer()
    for i in range(CAPS['mesh_vegetation_cut']): rows.u64(veg[i] if i < len(veg) else 0)
    b, a = rows.finish(); p.sub(b, a)

    nmpc = as_int(val('NMESH_PREPASS_CUT')); mpc = parse_mesh_prepass_cut(val('MESH_PREPASS_CUT'), nmpc)
    p.u32(nmpc)
    zmpc = row_mesh_prepass_cut(0, 0, 0, 0)
    b, a = pack_rows([row_mesh_prepass_cut(*r) for r in mpc], CAPS['mesh_prepass_cut'], zmpc); p.sub(b, a)   # "has" is 0/1 stored as the fourth uint64, as the C macro itself does

    nfst = as_int(val('NFPS_STEPS')); fst = parse_fps_steps(val('FPS_STEPS'), nfst)
    p.u32(nfst)
    zfst = row_fps_steps('', 0, 0, 0, [])
    b, a = pack_rows([row_fps_steps(*r) for r in fst], CAPS['fps_steps'], zfst); p.sub(b, a)   # dm_pf_fps_steps_t matches hle_fpslock.c's own steps_row_t field order

    ndrs = as_int(val('NDRS_CTL')); drs = parse_drs_ctl(val('DRS_CTL'), ndrs)
    p.u32(ndrs)
    zdrs = row_drs_ctl('', 0, 0, 0, 0)
    b, a = pack_rows([row_drs_ctl(*r) for r in drs], CAPS['drs_ctl'], zdrs); p.sub(b, a)

    # Every simple scalar key and u64 key list appended to LAYOUT after drs_ctl: packed from the tables (macro found through SCALAR or ARRAY_NAMES, width
    # through LAYOUT), so a new key needs no edit here. Its order in the profile.bin is its order in LAYOUT.
    for field, typ in LAYOUT[[n for n, _ in LAYOUT].index('drs_ctl') + 1:]:
        macro = FIELD_MACRO.get(field)
        problem = appended_field_problem(field, typ)
        if problem: sys.exit(f'gen_runtime_profile.py: {problem}')
        if m := re.fullmatch(r'u64\[(\d+)\]', typ):   # a list, its count in the n<field> key before it
            words = parse_flat_u64(val(field.upper()), as_int(val('N' + field.upper())))
            if len(words) > int(m[1]): sys.exit(f'gen_runtime_profile.py: {g.id}: {field} has {len(words)} words, past its capacity {m[1]}')
            rows = Packer()
            for i in range(int(m[1])): rows.u64(words[i] if i < len(words) else 0)
            b, a = rows.finish(); p.sub(b, a)
            continue
        (p.u32 if typ == 'u32' else p.u64)(as_int(val(macro)))

    out, _ = p.finish()
    return out


# --- generated C regions --------------------------------------------------------------------------------------------------------------------------
# One source for four C files (SCALAR + LAYOUT above; the notes/casts/array declarations below are the only per-field extras). Each file holds one
# region between a BEGIN and an END marker line; `c-regions --write` rewrites the regions, `--check` (and tests/test_runtime_profile_regions.py)
# fails when a file differs from what the tables generate. Everything outside the markers is hand-written and untouched.

# Field comments carried into profile_rt.h (struct field) and game_profile_generic.h (the #define) for the field.
FIELD_NOTES = {
    'magic': 'DM_PROFILE_MAGIC: a file of another kind is refused',
    'schema': 'DM_PROFILE_MAGIC, DM_PROFILE_SCHEMA_VERSION (gen_runtime_profile.py): a mismatch is refused, never silently defaulted',
    'push_desc_qcom_old_off': 'game.tsv push_desc_qcom_old off (vka_pso.c layout_slow)',
    'avc_low_latency': 'game.tsv avc_low_latency (movie_avc_android.c)',
    'movie_nv12_colorspace': 'game.tsv movie_nv12_colorspace (hle_movie.c)',
    'sb_gw': 'game.tsv sb_gw on (vka_draw.c stage_writes)',
    'image_raw32': 'profile image_raw32 (vka_tex_desc.c id_view)',
    'tbuf_copy_off': 'game.tsv tbuf_copy off (vka_draw.c tbuf_view)',
    'sparse_plain_all': "profile sparse_plain_all: 0 not set (the replay's default, on), 1 on, 2 off (vka_sparse_plain.h; vka_tex.c storage_mode / vka_tex_sync.c vka_tex_mirror_mip)",
    'baseline': 'game.tsv baseline (vka_ctl.c gate_default: below a default gate\'s epoch the game keeps its old default)',
    'gpu_ts_segment': "game.tsv gpu_timestamps: 0 not set (the host's default, segment), 1 segment, 2 submission (engine/gfx/nvn/nvn_gpu_ts.h)",
    'address_space': "game.tsv address_space, the NPDM's address space type: 39 = the Switch's 64 GB alias region (hle_svc.c mem_init_once, guest_layout.h)",
    'ikb_appear_delay': 'game.tsv ikb_appear_delay (hle_swkbd.c h_ikb_Appear)',
    'ikb_word_guard': 'game.tsv ikb_word_guard (hle_swkbd.c h_ikb_UnsetWords)',
    'audio_clock_own': 'game.tsv audio_clock own (peanuts.c peanuts_tick: the audio follower counts no frames)',
    'depth_mode': 'game.tsv depth_mode: 0 not set, 1 gl (near = -w), 2 zero (near = 0) (vka_pso.c pcl_open, the first launch\'s shader parts)',
    'mem_fileback': 'game.tsv mem_fileback on (vka_mem.c fb_kinds)',
    'pool_giveback_async': 'game.tsv pool_giveback async (vka_mem.c giveback_async)',
    'ncentroid_input': 'game.tsv centroid_input rows times two: the words of centroid_input (vka_shader.c vka_shader_centroid_loc)',
    'nd16_pass_end': 'game.tsv d16_pass_end rows (vka_draw.c d16_pass_end)',
    'centroid_input': 'game.tsv centroid_input: pixel shader key, input location, two words a row (vka_shader.c centroid_input)',
    'd16_pass_end': 'game.tsv d16_pass_end: pixel shader keys (vka_draw.c d16_pass_end)',
}
# Scalar macros whose call sites want an int (the field itself keeps its LAYOUT width): the #define casts, and the dump files print it as %d.
INT_CAST = {'MOVIE_NV12_COLORSPACE', 'IKB_APPEAR_DELAY', 'DEPTH_MODE'}
# The C declaration of every LAYOUT field that is not a plain u32 / u64 / char[N] / u32[N]: arrays and row arrays, whose row types and caps live in profile_rt.h.
ARRAY_DECL = {
    'modules': 'char modules[DM_PROFILE_MODULES_CAP][32]',
    'display_versions': 'dm_pf_display_version_t display_versions[DM_PROFILE_DISPLAY_VERSIONS_CAP]',
    'window_fn': 'dm_pf_window_fn_t window_fn[DM_PROFILE_WINDOW_FN_CAP]',
    'subgroup_one_lane': 'uint64_t subgroup_one_lane[DM_PROFILE_SUBGROUP_ONE_LANE_CAP]',
    'mesh_vegetation_cut': 'uint64_t mesh_vegetation_cut[DM_PROFILE_MESH_VEGETATION_CUT_CAP]',
    'mesh_prepass_cut': 'dm_pf_mesh_prepass_cut_t mesh_prepass_cut[DM_PROFILE_MESH_PREPASS_CUT_CAP]',
    'fps_steps': 'dm_pf_fps_steps_t fps_steps[DM_PROFILE_FPS_STEPS_CAP]',
    'drs_ctl': 'dm_pf_drs_ctl_t drs_ctl[DM_PROFILE_DRS_CTL_CAP]',
}
REGION_BEGIN = '// BEGIN GENERATED by engine/peanuts/profile/gen_runtime_profile.py c-regions (edit SCALAR/LAYOUT there, then run `c-regions --write`): '
REGION_END = '// END GENERATED: '
C_REGION_FILES = {   # path from the repo root -> region name
    'engine/peanuts/profile/profile_rt.h': 'struct-fields',
    'engine/peanuts/profile/game_profile_generic.h': 'scalar-defines',
    'engine/peanuts/profile/test/dump_const.c': 'scalar-dump',
    'engine/peanuts/profile/test/dump_runtime.c': 'scalar-dump',
}


def c_decl(field, typ):
    if field in ARRAY_DECL: return ARRAY_DECL[field]
    m = re.fullmatch(r'(u32|u64|char)(?:\[(\d+)\])?', typ)
    if not m: sys.exit(f'gen_runtime_profile.py: LAYOUT field {field} has type {typ}, which needs an ARRAY_DECL row')
    base = {'u32': 'uint32_t', 'u64': 'uint64_t', 'char': 'char'}[m[1]]
    if m[1] == 'char' and not m[2]: sys.exit(f'gen_runtime_profile.py: LAYOUT field {field}: char needs a length')
    return f'{base} {field}' + (f'[{m[2]}]' if m[2] else '')


def region_struct():
    out = []
    for field, typ in LAYOUT:
        note = FIELD_NOTES.get(field)
        out.append(f'    {c_decl(field, typ)};' + (f'   // {note}' if note else ''))
    return out


def region_defines():
    out = []
    for macro, (field, _) in SCALAR.items():
        note = FIELD_NOTES.get(field)
        rhs = f'((int)g_profile.{field})' if macro in INT_CAST else f'(g_profile.{field})'
        out.append(f'#define DM_GAME_{macro} {rhs}' + (f'   // {note}' if note else ''))
    return out


def dump_fmt(field, kind):   # (printf format, cast) of one scalar in both dump files; the same text on both sides keeps their diff meaningful
    if kind == 'str': return '%s', ''
    if dict(LAYOUT)[field] == 'u64' and FIELD_MACRO[field] not in INT_CAST: return '%llu', '(unsigned long long)'
    return '%d', '(int)'


def region_dump(runtime):
    out = []
    for macro, (field, kind) in SCALAR.items():
        fmt, cast = dump_fmt(field, kind)
        src = f'p->{field}' if runtime else f'DM_GAME_{macro}'
        out.append(f'    printf("{field}={fmt}\\n", {cast}{src});')
    return out


def region_text(path):
    name = C_REGION_FILES[path]
    return {'struct-fields': region_struct, 'scalar-defines': region_defines}.get(name, lambda: region_dump(path.endswith('dump_runtime.c')))()


def splice(path, text, body):
    name = C_REGION_FILES[path]
    b, e = REGION_BEGIN + name, REGION_END + name
    lines = text.split('\n')
    try: i, j = lines.index(b), lines.index(e)
    except ValueError: sys.exit(f'gen_runtime_profile.py: {path}: marker lines "{b}" / "{e}" not found')
    return '\n'.join(lines[:i + 1] + body + lines[j:])


# the fields before drs_ctl are packed one by one in build_profile_bytes; a key added there would not be packed, so new keys are appended after drs_ctl
FIXED_FIELDS = 57   # LAYOUT's fields up to and including drs_ctl


def appended_field_problem(field, typ):
    """Why a field appended after drs_ctl cannot be packed by the loop in build_profile_bytes, or None"""
    macro = FIELD_MACRO.get(field)
    if re.fullmatch(r'u64\[\d+\]', typ):
        if field.upper() not in ARRAY_NAMES or FIELD_MACRO.get('n' + field) != 'N' + field.upper():
            return f'LAYOUT field {field} is {typ}: a list appended after drs_ctl needs an ARRAY_NAMES row and the SCALAR count N{field.upper()}'
        return None
    if macro is None: return f'LAYOUT field {field} has no SCALAR row (add one: macro -> (field, kind))'
    if typ not in ('u32', 'u64'): return f'LAYOUT field {field} is {typ}: a key appended after drs_ctl is a number (u32 or u64), or a list of u64; a string needs its own encoder'
    return None


def layout_problems():
    names = [n for n, _ in LAYOUT]
    out = []
    if 'drs_ctl' not in names or names.index('drs_ctl') + 1 != FIXED_FIELDS:
        out.append('a field was inserted before drs_ctl: append new keys at the end of LAYOUT (the fields before drs_ctl are packed by hand)')
    else:
        out += [p for p in (appended_field_problem(f, t) for f, t in LAYOUT[FIXED_FIELDS:]) if p]
    return out


def c_regions(write):
    """Paths whose marked region differs from what SCALAR/LAYOUT generate (rewritten when write is set)."""
    for problem in layout_problems(): sys.exit(f'gen_runtime_profile.py c-regions: {problem}')
    root = HERE.parent.parent.parent
    stale = []
    for path in C_REGION_FILES:
        f = root / path
        old = f.read_text(); new = splice(path, old, region_text(path))
        if new != old:
            stale.append(path)
            if write: f.write_text(new)
    return stale


def schema_stamp_h():
    # A header, not a .c (G-2/G-3 fix): both are compile-time constants (DM_PROFILE_SCHEMA_VERSION for the schema check, DM_PROFILE_LAYOUT_SIZE for
    # profile_rt.h's _Static_assert against sizeof(dm_game_profile_t)), generated once per generic host build, not per title.
    return (f'// generated by engine/peanuts/profile/gen_runtime_profile.py schema-stamp. One per generic host build, not per title. Do not edit.\n'
            f'#pragma once\n#define DM_PROFILE_SCHEMA_VERSION {schema_version()}u\n#define DM_PROFILE_LAYOUT_SIZE {layout_size()}\n')


def main():
    a = sys.argv[1:]
    if len(a) == 3 and a[0] == 'profile':
        g = gamepy.load(a[1]); Path(a[2]).write_bytes(build_profile_bytes(g))
    elif len(a) == 4 and a[0] == 'profile-modules':
        g = gamepy.load(a[1]); modules = [m for m in a[3].split(',') if m]
        Path(a[2]).write_bytes(build_profile_bytes(g, modules_override=modules))
    elif len(a) == 3 and a[0] == 'seed':
        g = gamepy.load(a[1]); p = g.dir / gamepy.SEED
        Path(a[2]).write_bytes(p.read_bytes() if p.is_file() else b'')
    elif len(a) == 2 and a[0] == 'schema-stamp':
        Path(a[1]).write_text(schema_stamp_h())
    elif len(a) == 2 and a[0] == 'c-regions' and a[1] in ('--write', '--check'):
        stale = c_regions(a[1] == '--write')
        if a[1] == '--write': print(f'c-regions: rewrote {len(stale)} file(s)' + ''.join(f'\n  {x}' for x in stale))
        elif stale: sys.exit('c-regions: stale (run gen_runtime_profile.py c-regions --write): ' + ', '.join(stale))
        else: print('c-regions: up to date')
    elif a == ['schema']:
        print(schema_version())
    elif a == ['check-all']:
        games = gamepy.all_games()
        for g in games: build_profile_bytes(g)   # raises/exits on any unknown macro or shape mismatch
        print(f'gen_runtime_profile.py check-all: {len(games)} profiles, all macros known, schema {schema_version():#010x}, layout {layout_size()} bytes')
    else:
        sys.exit('usage: gen_runtime_profile.py profile <id> <out.bin> | profile-modules <id> <out.bin> <mod1,mod2,...> | seed <id> <out.bin> | '
                 'schema-stamp <out.h> | c-regions --write|--check | schema | check-all')


if __name__ == '__main__':
    main()
