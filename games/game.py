#!/usr/bin/env python3
# Game profiles: games/<base game title ID>/game.tsv (key <TAB> values..., lines starting with # are comments) + the shader tables (and patches.py, the rewriter's patches of the game's builds) in the same folder. The shader tools, the host build, iOS packaging and the NSP script take each game's constants from here.
# Usage: game.py list (list all profiles); game.py <id> <key> [<default>] (print that key's value, for shell; without a default a missing key is an error); game.py header <id> <out.h> (generate the host's game_profile.h);
#   game.py seed <id> <out.h> (the Android host's vk_prewarm_seed.h: the profile's vk_prewarm.bin, the pipeline keys a first start makes ahead, as bytes; engine/gfx/vk_android/vka_pwlist.h);
#   game.py dir <id> (print the profile folder); game.py link <id> <link> (point a symlink at the profile folder: make cannot take paths with spaces)
#   From Python: import game; g = game.load() (takes DM_GAME; there is no default game: unset is an error that lists the profiles); game.by_title(title ID); g.get / g.words / g.int / g.builds() / g.table(file name)
# The three large generated tables (LARGE_TABLES) of a game of this repository may be kept outside its folder: kits/tables/<title ID>.tsv then names each one
#   (name, git blob id, bytes) and its bytes are in the store (tables_store; python3 scripts/tables.py get fills it, peanuts-docs/development/tables.md).
#   g.table(name) is the one lookup: the folder's own file wins; a table the manifest names must be in the store with its bytes, or the tool stops; without a manifest
#   (the phone, a build kit, any older tree) the path is the folder's, as before. DM_TABLES_STORE names another store folder
# DM_GAMES_DIR (folders separated by ':') adds profile folders outside the repository, searched after games: the NSP script writes a provisional profile for a game without one into
#   <NSP folder>/<id>_build/profile/<id>/ and points DM_GAMES_DIR at <id>_build/profile, so the shader tools, the host build and build_ipa.sh all find it.
#   DM_GAMES_FIRST=1 searches DM_GAMES_DIR before games (the NSP script's --provisional: a provisional profile for a game that has one in games, to test the guesses)
import hashlib, os, re, sys
from pathlib import Path
from typing import cast   # PEANUTS(upstream-candidate): regex results validated below before use

HERE = Path(__file__).resolve().parent
LARGE_TABLES = ('shader_map.tsv', 'shader_pairs.tsv', 'pso_manifest.tsv')   # the generated tables the store may hold (table_path); the list is here only


# Memory keys almost every profile repeats (mem_stack in 214 of 218, app_pool in 200 when this was written): a profile states them only when it
# differs (peanuts-docs/project/ARCHITECTURE.md P2). A profile that has the row keeps it.
KEY_DEFAULTS = {'mem_stack': '0x10000000', 'app_pool': '0xCD500000'}
GPU_TS_VALUE = {'': 0, 'segment': 1, 'submission': 2}   # gpu_timestamps as DM_GAME_GPU_TS_SEGMENT (engine/gfx/nvn/nvn_gpu_ts.h)
SPARSE_PLAIN_VALUE = {'': 0, 'on': 1, 'off': 2}   # PEANUTS: sparse_plain_all as DM_GAME_SPARSE_PLAIN_ALL (engine/gfx/vk_android/vka_sparse_plain.h sparse_plain_all_default)
HOST_ON_VALUE = {'': 0, 'on': 1, 'off': 2}   # enc_thread, vconv_range as DM_GAME_ENC_THREAD, DM_GAME_VCONV_RANGE: 0 not set (the host's default, on), 1 on, 2 off (the old path)


class Game:
    def __init__(self, d):
        self.dir = Path(d).resolve(); self.id = self.dir.name; self.rows = []
        for line in (self.dir / 'game.tsv').read_text(encoding='utf-8').splitlines():
            if not line.strip() or line.lstrip().startswith('#'): continue
            c = line.split('\t'); self.rows.append((c[0].strip(), [v.strip() for v in c[1:]]))

    def values(self, key):   # every row of this key (keys such as build repeat)
        return [v for k, v in self.rows if k == key]

    def get(self, key, default=None):
        r = self.values(key)
        if r: return '\t'.join(r[0])
        if default is None and key in KEY_DEFAULTS: return KEY_DEFAULTS[key]
        if default is None: raise KeyError(f'{self.dir / "game.tsv"} has no key {key}')
        return default

    def words(self, key, default=None): return self.get(key, default).split()
    def int(self, key): return int(self.get(key), 0)
    def table(self, name): return table_path(self.dir, name)

    @property
    def title_id(self): return int(self.get('title_id'), 16)

    def builds(self):
        """{version: {'display': display version, module name: build ID, ...}}"""
        out = {}
        for ver, disp, *mods in self.values('build'):
            out[ver] = dict([('display', disp)] + [tuple(m.split('=', 1)) for m in mods])
        return out

    def pairs(self, key, default=None):   # "a=b c=d" → [(a, b), (c, d)]; default: as get's (a missing key raises without one)
        return [tuple(w.split('=', 1)) for w in self.words(key, default)]

    def cheats(self):
        """The profile's cheat files (cheats rows, a path relative to the profile folder each): [Path]. Each is an Atmosphère-format file named as dmnt and the host's
        engine (engine/host/hle_cheats.c) pick it, the first 16 hex digits of a main build ID in upper case + .txt, and that build must be one of the profile's build rows:
        the name is the file's build gate (a file of another build never loads). Raises ValueError naming the row otherwise"""
        mains = {b['main'][:16].upper() for b in self.builds().values() if len(b.get('main', '')) >= 16}
        out = []
        for row in self.values('cheats'):
            rel = row[0] if row else ''
            p = (self.dir / rel).resolve()
            if not rel or self.dir not in p.parents: raise ValueError(f'{self.id}: cheats {rel!r}: a file in the profile folder')
            if not re.fullmatch(r'[0-9A-F]{16}\.txt', p.name): raise ValueError(f'{self.id}: cheats {rel}: the name must be the main build ID\'s first 16 hex digits, upper case, + .txt')
            if p.stem not in mains: raise ValueError(f'{self.id}: cheats {rel}: build {p.stem} is none of the profile\'s main builds ({", ".join(sorted(mains)) or "none"})')
            if not p.is_file(): raise ValueError(f'{self.id}: cheats {rel}: no such file')
            out.append(p)
        return out


def tables_store(repo=None):
    """The folder of the large tables' bytes, <git blob id>/<table name> each: DM_TABLES_STORE, else peanuts-tables in the clone's git folder (one store for
    every linked worktree of the clone), else, for a tree that is no git checkout, a folder of the user's cache"""
    if os.environ.get('DM_TABLES_STORE'): return Path(os.environ['DM_TABLES_STORE'])
    repo = Path(repo) if repo else HERE.parent
    dot = repo / '.git'
    if dot.is_dir(): return dot / 'peanuts-tables'
    if dot.is_file():   # a linked worktree: .git names its own folder, whose commondir names the clone's
        try:
            own = (repo / dot.read_text(encoding='utf-8').split('gitdir:', 1)[1].strip()).resolve()
            common = own / 'commondir'
            return ((own / common.read_text(encoding='utf-8').strip()).resolve() if common.is_file() else own) / 'peanuts-tables'
        except (OSError, IndexError): pass
    cache = os.environ.get('XDG_CACHE_HOME') or (os.environ.get('LOCALAPPDATA') if os.name == 'nt' else '') or Path.home() / '.cache'
    return Path(cache) / 'peanuts-native' / 'tables'


def table_rows(title_id, repo=None):
    """{table name: (git blob id, bytes)} of kits/tables/<title ID>.tsv: the large tables of the game that are not in its folder. {} without the file"""
    f = (Path(repo) if repo else HERE.parent) / 'kits' / 'tables' / f'{title_id}.tsv'
    try: text = f.read_text(encoding='utf-8')
    except (FileNotFoundError, NotADirectoryError): return {}
    out = {}
    for l in text.splitlines():
        if not l or l.startswith('#'): continue
        c = l.split('\t')
        if len(c) != 3 or c[0] not in LARGE_TABLES or not re.fullmatch('[0-9a-f]{40}', c[1]) or not c[2].isdigit() or c[0] in out:
            raise SystemExit(f'[RED] {f}: not a row of a large table (name, git blob id, bytes), or a second one of its name: {l!r}')
        out[c[0]] = (c[1], int(c[2]))
    return out


_HASHED = set()   # the store files whose bytes this process has checked (stored_table)


def stored_table(title_id, name, repo=None):
    """The store's file of a table kits/tables/<title ID>.tsv names, None when it names none. A named table that is not in the store with the manifest's size
    stops the tool: read as missing it would change every digest of the game without a word. So does a stored file with other bytes than the manifest's blob
    id. The size is read on every call; the bytes are hashed once a process, the first time it returns the file"""
    row = table_rows(title_id, repo).get(name)
    if row is None: return None
    p = tables_store(repo) / row[0] / name
    try: size = p.stat().st_size
    except OSError: size = None
    if size != row[1]:
        why = '' if size is None else f'; the stored file has {size} bytes, not {row[1]}'
        raise SystemExit(f'[RED] {title_id}/{name} is not here (kits/tables/{title_id}.tsv names it{why}): run python3 scripts/tables.py get')
    if str(p) not in _HASHED:
        h = hashlib.sha1(b'blob %d\0' % size)   # git's blob id of the bytes
        with open(p, 'rb') as f:
            for part in iter(lambda: f.read(1 << 20), b''): h.update(part)
        if h.hexdigest() != row[0]:
            raise SystemExit(f'[RED] {title_id}/{name}: the stored file {p} has other bytes than kits/tables/{title_id}.tsv names (blob {row[0][:12]}):'
                             ' delete it and run python3 scripts/tables.py get')
        _HASHED.add(str(p))
    return p


def table_path(d, name):
    """A file of the profile folder d. One of LARGE_TABLES of a profile of this repository's games folder that is not in the folder: the store's, when the
    manifest names it (stored_table). Everything else is the folder's own path, there or not: a file of the folder, another table, a profile from
    elsewhere (DM_GAMES_DIR, a copy), a table the game never had, and every tree without manifests"""
    p = Path(d) / name
    if name not in LARGE_TABLES or p.exists(): return p
    real = p.parent.resolve()
    return stored_table(real.name, name) or p if real.parent == HERE else p


def extra_dirs():   # profile folders outside the repository (DM_GAMES_DIR), searched after games
    return [Path(p) for p in os.environ.get('DM_GAMES_DIR', '').split(':') if p]


def search_dirs():   # games, then DM_GAMES_DIR; DM_GAMES_FIRST=1 the other way round
    return extra_dirs() + [HERE] if os.environ.get('DM_GAMES_FIRST') else [HERE] + extra_dirs()


def find_dir(name):   # the profile folder of a title ID (the first of search_dirs that has it); a path is taken as is
    if os.sep in str(name): return Path(name)
    return next((d / name for d in search_dirs() if (d / name / 'game.tsv').exists()), HERE / name)


def load(name=None):
    name = name or os.environ.get('DM_GAME')
    if not name:   # there is no default game
        have = ', '.join(f'{g.id} ({g.get("name", "")})' for g in all_games())
        raise SystemExit(f'[RED] DM_GAME is not set: pick a game profile by base game title ID: {have}')
    d = find_dir(name)
    if not (d / 'game.tsv').exists():   # profile folders are named after the base game's title ID (the old names smbw / fe_engage are gone)
        have = ', '.join(f'{g.id} ({g.get("name", "")})' for g in all_games())
        raise SystemExit(f'[RED] no game profile {d / "game.tsv"} (DM_GAME / GAME take the base game title ID: {have})')
    return Game(d)


def all_games():
    out, seen = [], set()
    for root in search_dirs():
        if not root.is_dir(): continue
        for d in sorted(root.iterdir()):
            if (d / 'game.tsv').exists() and d.name not in seen: seen.add(d.name); out.append(Game(d))
    return out


def by_title(tid):
    return next((g for g in all_games() if g.title_id == tid), None)


def by_build(main_id):   # the profile whose build rows register this main build ID (a release of the same build under another title ID: the NSP script's same_build)
    return next((g for g in all_games() if any(b.get('main') == main_id for b in g.builds().values())), None)


def scene_args(g):
    """The profile's scene_arg rows (the Android launcher's 3D scene choices that the game's engine takes as arguments, DM_GAME_ARGS_ADD; build.gradle sceneOf):
    <name> <scale or -> <arguments, {s} for the scale> <label> → [(name, scale or None, the arguments with {s} replaced, label)]. ValueError on a malformed row"""
    out, seen = [], {r[0] for r in g.values('scene_scale') if r} | {r[0] for r in g.values('res_preset') if r}
    for r in g.values('scene_arg'):
        usage = f'scene_arg takes <name> <scale or -> <arguments, each starting with -, {{s}} for the scale; no | ; " \\> <label>: {r}'
        if len(r) < 4 or not re.fullmatch(r'[A-Za-z0-9_-]+', r[0]) or not r[3].strip(): raise ValueError(usage)
        name, sc, args, label = r[0], r[1], r[2].split(), ' '.join(r[3:]).strip()
        if name in seen: raise ValueError(f'scene_arg {name}: the name is taken (another scene_arg, a scene_scale or a res_preset)')
        seen.add(name)
        if not args or any(not a.startswith('-') or len(a) < 2 for a in args) or any(c in r[2] + label for c in '|;"\\'): raise ValueError(usage)
        if sc == '-':
            if '{s}' in r[2]: raise ValueError(f'scene_arg {name}: {{s}} needs a scale: {r}')
            scale = None
        else:
            try: scale = float(sc)
            except ValueError: raise ValueError(usage) from None   # PEANUTS(upstream-candidate): report the profile usage without conversion context
            if not 0 < scale <= 4 or '{s}' not in r[2]: raise ValueError(f'scene_arg {name}: a scale (above 0, at most 4) goes into the arguments as {{s}}: {r}')
        out.append((name, scale, ' '.join(a.replace('{s}', sc) for a in args), label))
    return out


def header(g):
    """the host's game_profile.h: the profile constants the host uses, as macros"""
    q = lambda s: '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'
    mods = g.words('modules')
    vers = ', '.join('{' + q(b['main']) + ', ' + q(b['display']) + '}' for b in g.builds().values() if 'main' in b)
    pi = g.get('present_interval', 'game')   # present interval: game = as the game sets it (as on the Switch), display = one frame per display tick
    if pi not in ('game', 'display'): sys.exit(f'{g.id}: present_interval must be game or display: {pi}')
    ft = g.get('fps_target', '0')   # frame rate cap of the rewriter's frame step (FRAME_STEP: the profile's patches.tsv step rows or its patches.py: Tears of the Kingdom 1.4.3, Breath of the Wild 1.9.0) or of the engine's own frame limit (hle_fpslock.c): 0 = the game's own step, 30 / 60
    if ft not in ('0', '30', '60'): sys.exit(f'{g.id}: fps_target must be 0, 30 or 60: {ft}')
    fl = g.get('fps_limit', '0')   # Android: the host's frame limiter's default (hle_fpslock.c fps_limit_wait, a wait before each present): 0 = none, else at most that many frames a second; DM_FPS_LIMIT and the launcher's choice override it
    if not fl.isdigit() or int(fl) and not 10 <= int(fl) <= 60: sys.exit(f'{g.id}: fps_limit must be 0 (none) or 10 to 60 frames a second: {fl}')
    modes = g.get('fps_modes', '')
    if modes:
        rates = modes.split(',')
        if len(g.values('fps_modes')) != 1 or '60' not in rates or any(v not in ('20','30','40','45','60','90','120') for v in rates) or len(set(rates)) != len(rates) or rates != sorted(rates, key=int):
            sys.exit(f'{g.id}: fps_modes must be unique ascending supported rates including 60')
    for row in g.values('fps_plan_120'):
        if len(row) != 4 or not re.fullmatch(r'[0-9a-f]{32}', row[0]):
            sys.exit(f'{g.id}: invalid reviewed fps_plan_120')
    if g.values('fps_plan_120') and '120' not in modes.split(','):
        sys.exit(f'{g.id}: fps_plan_120 requires fps_modes including 120')
    # PEANUTS: ue_malloc <main build> <layout> <obj> <vtable> <cut> <cut_insn>: Unreal's allocator at fixed addresses of one registered main build (hle_uemalloc.c, ue_malloc_row.h; build.gradle ueMallocOf)
    mains, seen_ue = {b.get('main') for b in g.builds().values()}, set()
    for row in g.values('ue_malloc'):
        hx = lambda v, digits=16: re.fullmatch(r'0x[0-9a-f]{1,%d}' % digits, v) is not None
        if len(row) != 6 or row[0] not in mains or row[0] in seen_ue or row[1] not in ('UE5', 'UE4_27', 'UE5_6', 'UE3', 'UE4_20') \
                or not all(hx(v) for v in row[2:5]) or not hx(row[5], 8) or int(row[5], 16) == 0 \
                or int(row[2], 16) % 8 or int(row[3], 16) % 8 or int(row[4], 16) % 4:
            sys.exit(f'{g.id}: ue_malloc takes <registered main build, once> <UE5 | UE4_27 | UE5_6 | UE3 | UE4_20> <object 0x…, 8-aligned> <vtable 0x…, 8-aligned> <cut 0x…, 4-aligned> <cut instruction 0x…, 32-bit, not 0>: {row}')
        seen_ue.add(row[0])
    fh = g.get('fps_hold', 'on')   # whether the frame step may hold a frame longer than the cap's vsyncs when frames come late (nvn_present.c fstep_tick): on / off
    if fh not in ('on', 'off'): sys.exit(f'{g.id}: fps_hold must be on or off: {fh}')
    try: g.cheats()   # the cheat files' names (their build gate): the host does not compile them in, but a wrong name would never load
    except ValueError as e: sys.exit(str(e))
    utp = g.get('ue_texture_pool', '0')   # Unreal's r.Streaming.PoolSize in MB, raised to this on the Mac (hle_uecvar.c; DM_UE_TEXTURE_POOL overrides, and turns it on for iOS): 0 = the game's own pool
    if not utp.isdigit(): sys.exit(f"{g.id}: ue_texture_pool must be megabytes (0 = the game's own pool): {utp}")
    ufc = g.get('ue_fps_cvar', 't.MaxFPS')   # the Unreal console variable the host writes fps_target into (hle_fpslock.c; found by name by the rewriter, ue_cvar.py NAMES): a game's own frame limit its settings apply to t.MaxFPS
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_.]{0,30}', ufc): sys.exit(f'{g.id}: ue_fps_cvar must be a console variable name: {ufc}')
    ps = g.get('present_snap', 'off')   # present snapshots by default (nvn_mtl.m mtl_snap_on; DM_PRESENT_SNAP and the iOS launcher's Frame buffering override it): on / off
    if ps not in ('on', 'off'): sys.exit(f'{g.id}: present_snap must be on or off: {ps}')
    p4 = g.get('pso_mtl4', 'off')   # render pipelines through MTL4Compiler on iOS by default, with the pipeline archive and hybrid pipelines (on by default on the Mac; DM_PSO_MTL4 overrides): on / off
    if p4 not in ('on', 'off'): sys.exit(f'{g.id}: pso_mtl4 must be on or off: {p4}')
    pg = g.words('pso_gpu', '')   # GPU architectures the app gets the pipeline archive made offline for (the NSP script's --gpu, build_ipa.sh): when pso_mtl4 is on the app gets these instead of the default g18p, the A19 / A19 Pro of the iPhone 17 family (e.g. 'applegpu_g19p' for a device of the family after it); unset → the default. Whitespace-separated tokens, with or without the applegpu_ prefix
    if pg and (len(pg) > 4 or any(w == 'none' or not re.fullmatch(r'(applegpu_)?[A-Za-z0-9]+', w) for w in pg)):
        sys.exit(f"{g.id}: pso_gpu takes 1-4 whitespace-separated GPU architectures such as 'g18p applegpu_g19p' (each an optional applegpu_ prefix then an alphanumeric token; there is no none: omit the key for g18p with pso_mtl4 on, or no archive with pso_mtl4 off): {pg}")
    et = g.get('enc_thread', '')   # Metal encoding on its own thread on the Mac (nvn_rec.h rec_on): unset = the host's default (on, as on iOS for every game), off = on the submit thread; DM_NVN_ENC_THREAD overrides
    if et not in ('', 'on', 'off'): sys.exit(f'{g.id}: enc_thread must be on or off: {et}')
    cp = g.get('core_preempt', 'off')   # same-core preemption approximation (hle_thread.c): on / off; PEANUTS: lock, one core's threads take turns (DM_CORE_PREEMPT=lock) for the first 20 s; lock_run, for the whole run
    if cp not in ('on', 'off', 'lock', 'lock_run'): sys.exit(f'{g.id}: core_preempt must be on, off, lock or lock_run: {cp}')
    aba = g.get('alloc_big_align', 'off')   # nn::mem::StandardAllocator::Allocate aligns blocks of 64 KB or more to 64 KB (hle_os.c; Vanillaware's memory pool storage): on / off
    if aba not in ('on', 'off'): sys.exit(f'{g.id}: alloc_big_align must be on or off: {aba}')
    for rc in g.values('romfs_check'):   # a RomFS file line that tells the version's own data from another version's (the Android launcher's RomfsCheck: Prepare and the card): <path> <line> <expected | main>
        if len(rc) != 3 or not rc[0] or rc[0].startswith('/') or '..' in rc[0].split('/') or not rc[1].isdigit() or int(rc[1]) < 1 or not rc[2].strip() or any(c in ''.join(rc) for c in '|;'):
            sys.exit(f"{g.id}: romfs_check takes <path in the RomFS> <line, from 1> <expected line (no | or ;), or main for the version's main build ID>: {rc}")
    try: scene_args(g)   # the launcher's 3D scene choices passed as game arguments (build.gradle sceneOf, SceneRes)
    except ValueError as e: sys.exit(f'{g.id}: {e}')
    aw = g.get('android_window', '')   # the Android launcher's default Game resolution for this game when the player chose none (Prefs.gameWindow): one of Prefs.WINDOWS
    if aw and aw not in ('1920x1080', 'original', '1280x720'): sys.exit(f'{g.id}: android_window must be 1920x1080, original or 1280x720: {aw}')
    # PEANUTS: the Android launcher's Console mode row and firmware-font check (build.gradle, Profile columns 50-53; ScreenMode, FontGate): facts of the game, not title IDs in the app
    # screen_mode <free|always|low_ram|default> [note]: one row; the older keys screen_mode_free, screen_mode_handheld and screen_mode_note mean the same and still work
    sm = [g.get('screen_mode', '').split('\t')] * len(g.values('screen_mode'))   # (get: the ledger reads the key's default here)
    if len(sm) > 1 or (sm and (not sm[0] or sm[0][0] not in ('free', 'always', 'low_ram', 'default'))): sys.exit(f'{g.id}: screen_mode takes one row: free, always, low_ram or default, then an optional note: {sm}')
    if sm and any(g.values(k) for k in ('screen_mode_free', 'screen_mode_handheld', 'screen_mode_note')): sys.exit(f'{g.id}: screen_mode replaces screen_mode_free, screen_mode_handheld and screen_mode_note: keep one form')
    smf = ('1' if sm[0][0] == 'free' else '0') if sm else g.get('screen_mode_free', '0')   # 1: op_mode handheld for speed only, the player may choose the mode
    if smf not in ('0', '1') or (smf == '1' and g.get('op_mode', 'console') != 'handheld'): sys.exit(f'{g.id}: screen_mode free (screen_mode_free 1) only goes with op_mode handheld: {smf}')
    smh = (sm[0][0] if sm[0][0] in ('always', 'low_ram') else 'off') if sm else g.get('screen_mode_handheld', 'off')   # handheld by default although op_mode is console: always, or low_ram (a phone of 12 GB or less without a built-in gamepad)
    if smh not in ('off', 'always', 'low_ram') or (smh != 'off' and g.get('op_mode', 'console') != 'console'): sys.exit(f'{g.id}: screen_mode always or low_ram (screen_mode_handheld) must be one of those, and only with op_mode console: {smh}')
    smn = g.values('screen_mode_note') if not sm else ([sm[0][1:]] if len(sm[0]) > 1 else [])   # one sentence under the Console mode row: what a mode costs in this game
    if len(smn) > 1 or any(not ' '.join(r).strip() or any(c in ' '.join(r) for c in '"\\') for r in smn): sys.exit(f'{g.id}: screen_mode_note takes one row of text (no " or \\): {smn}')
    nff = g.get('needs_firmware_fonts', '0')   # 1: the game stops at boot with Android's fallback font; Play asks for the firmware first
    if nff not in ('0', '1'): sys.exit(f'{g.id}: needs_firmware_fonts must be 1 (or 0): {nff}')
    pl = g.get('pad_layout', 'simple')   # the virtual gamepad's first layout (DmGamepad.m; afterwards whatever the player switched to in game is kept): simple = 2D, full = 3D (D-pad, right stick, L3 / R3),
    if pl not in ('simple', 'full', 'touch'): sys.exit(f'{g.id}: pad_layout must be simple, full or touch: {pl}')   # touch = Tap (no control: every touch goes to the game's touch screen)
    sks = g.get('shader_key_skip', '')   # control-section bytes the shader keys hash as zeros, <offset>+<length> (nvn_program.c keys_hash, shader_split.py key_ctl; Batman: Arkham Knight: GLSLC's compile information, 0x770+0x78)
    m = re.fullmatch(r'(0x[0-9a-fA-F]+|\d+)\+(0x[0-9a-fA-F]+|\d+)', sks) if sks else None
    if sks and (not m or not 0x30 <= int(m[1], 0) or not 0 < int(m[2], 0) or int(m[1], 0) + int(m[2], 0) > 0x880 or (int(m[1], 0) < 0x760 and int(m[1], 0) + int(m[2], 0) > 0x700)):   # not over +0x700..+0x75f, the code area and compute fields the tools read
        sys.exit(f'{g.id}: shader_key_skip takes <offset>+<length> within the first 0x880 bytes of the control section, past its header (+0x30) and clear of +0x700..+0x75f: {sks}')
    sko, skl = (int(m[1], 0), int(m[2], 0)) if m else (0, 0)
    rcd = g.get('render_cond', 'on')   # NVN conditional rendering evaluated at replay, timestamp reports with counter 0 (nvn_mtl.m OP_RENDER_COND; DM_RENDER_COND overrides on the generic host): on (every game) / off
    if rcd not in ('on', 'off'): sys.exit(f'{g.id}: render_cond must be on or off: {rcd}')
    tfu = g.get('tex_flush_upload', 'off')   # textures written by the CPU into a pool and published with nvnMemoryPoolFlushMappedRange are uploaded like packaged ones (nvn_texture.c): on / off
    if tfu not in ('on', 'off'): sys.exit(f'{g.id}: tex_flush_upload must be on or off: {tfu}')
    tdu = g.get('tex_dirty_upload', 'off')   # with tex_flush_upload: a registered texture the CPU writes after init without any flush is uploaded too (dirty pages, vka_tex.c storage_mode): on / off
    if tdu not in ('on', 'off') or (tdu == 'on' and tfu != 'on'): sys.exit(f'{g.id}: tex_dirty_upload must be on or off, and needs tex_flush_upload on: {tdu}')
    tsf = g.get('tex_soft', 'off')   # large block-compressed packaged textures kept without their finest level (Android: vka_tex.c "Soft textures", vka_soft.h; from plumber-racer-2's nvn_mtl.m tex_soft): on / off
    if tsf not in ('on', 'off'): sys.exit(f'{g.id}: tex_soft must be on or off: {tsf}')
    avl = g.get('avc_low_latency', 'on')   # PEANUTS: Android: H.264 movies whose output order is their decode order on MediaCodec's low latency (movie_avc_android.c open_codec; DM_AVC_LOW_LATENCY overrides): on for every game
    if avl not in ('on', 'off'): sys.exit(f'{g.id}: avc_low_latency must be on or off: {avl}')   # PEANUTS
    auc = g.get('audio_clock', 'frames')   # PEANUTS: frames = the audio follower reads the game's pace from its presented frames (peanuts_audiosync.c); own = the game steps by measured time, none counted
    if auc not in ('frames', 'own'): sys.exit(f'{g.id}: audio_clock must be frames or own: {auc}')   # PEANUTS
    ikbd = g.get('ikb_appear_delay', '0')   # PEANUTS: Calc ticks between InlineKeyboard::Appear and prompting (hle_swkbd.c h_ikb_Appear); 0 = default (1 tick)
    if not ikbd.isdigit() or int(ikbd) > 120: sys.exit(f'{g.id}: ikb_appear_delay must be 0 (default 1 tick) to 120: {ikbd}')   # PEANUTS
    ikbwg = g.get('ikb_word_guard', 'off')   # PEANUTS: on/off (default off): fire UnsetUserWordInfo released callback only when SetUserWordInfo registered words (hle_swkbd.c)
    if ikbwg not in ('on', 'off'): sys.exit(f'{g.id}: ikb_word_guard must be on or off: {ikbwg}')   # PEANUTS
    mncs = g.get('movie_nv12_colorspace', '0')   # PEANUTS: override nv12-colorspace (1..5) in hle_movie.c md_format; 0 = from stream VUI
    if mncs not in ('0', '1', '2', '3', '4', '5'): sys.exit(f'{g.id}: movie_nv12_colorspace must be 0..5: {mncs}')   # PEANUTS
    # PEANUTS: Android, an integer-class shader image over a 4-byte texture of another class viewed as R32_UINT / R32_SINT (vka_tex_desc.c id_view; DM_VK_RAW32 overrides): on / off
    ir32 = g.get('image_raw32', 'off')
    if ir32 not in ('on', 'off'): sys.exit(f'{g.id}: image_raw32 must be on or off: {ir32}')
    # PEANUTS: Android, track uncompressed SPARSE plain-pool textures and mirror 2D_ARRAY / SPARSE plain mip copies (vka_tex.c; DM_VK_SPARSE_PLAIN_ALL overrides): unset = the
    # replay's default (on for every game since 0.1.11), on, or off (block-compressed SPARSE textures only and 2D-only mip mirroring, as before)
    spa = g.get('sparse_plain_all', '')
    if spa not in ('', 'on', 'off'): sys.exit(f'{g.id}: sparse_plain_all must be on or off: {spa}')
    pdq = g.get('push_desc_qcom_old', 'on')   # PEANUTS: Android, Qualcomm's driver before 512.800: draw / compute layouts with push descriptors (vka_pso.c layout_slow; DM_VK_PUSH_DESC overrides): on / off
    if pdq not in ('on', 'off'): sys.exit(f'{g.id}: push_desc_qcom_old must be on or off: {pdq}')   # PEANUTS
    sbg = g.get('sb_gw', 'off')   # PEANUTS: Android: a sized storage buffer's stores count as pending writes for buffer textures (vka_draw.c stage_writes, vka_tbuf.h vka_tbuf_sb_tb): the replay's default for every game now, so `on` changes nothing; read only so profiles that still set it build (profile.bin keeps the field)
    if sbg != 'on' and g.values('sb_gw'): sys.exit(f"{g.id}: sb_gw is on for every game (DM_VK_SB_GW=0 turns it off for a diagnostic run): only `on` is read, and it changes nothing: {sbg}")   # PEANUTS
    mfb = g.get('mem_fileback', 'on')   # Android: file-backed pools' default (vka_mem.c fb_kinds; DM_MEM_FILEBACK overrides): off for a game that makes and finalizes shader-code pools all the time
    if mfb not in ('on', 'off'): sys.exit(f"{g.id}: mem_fileback must be on or off: {mfb}")
    pgb = g.get('pool_giveback', 'sync')   # Android: where a finalized pool's placed memory is given back (vka_mem.c gpb_pool_del; DM_VK_GIVEBACK_ASYNC overrides): sync on the game's thread, async on a worker
    if pgb not in ('sync', 'async'): sys.exit(f"{g.id}: pool_giveback must be sync or async: {pgb}")
    gmi = g.get('guest_min_images', '0')   # PEANUTS: Android guest Vulkan: the most a game is told as the surface's minimum image count (vka_guest.c; DM_VK_GUEST_MIN_IMAGES overrides); 0 = the host's 3
    if not gmi.isdigit() or not 0 <= int(gmi) <= 8: sys.exit(f'{g.id}: guest_min_images must be 0 to 8: {gmi}')   # PEANUTS
    tbc = g.get('tbuf_copy', 'on')   # PEANUTS: Android: copy read-only texel buffers <= 1 MiB into scratch per submission (vka_draw.c tbuf_view; DM_VK_TBUF_COPY overrides): on / off
    if tbc not in ('on', 'off'): sys.exit(f'{g.id}: tbuf_copy must be on or off: {tbc}')   # PEANUTS
    vcr = g.get('vconv_range', '')   # vertex attributes converted on the CPU only over the vertices each draw reads (nvn_mtl.m vc_on): unset = the host's default (on), off = the whole bound range; DM_NVN_VCONV_RANGE overrides
    if vcr not in ('', 'on', 'off'): sys.exit(f'{g.id}: vconv_range must be on or off: {vcr}')
    mml = g.get('mem_map_limit', 'on')   # MapPhysicalMemory refused beyond the application pool, as on Horizon (hle_svc.c): on / off
    if mml not in ('on', 'off'): sys.exit(f'{g.id}: mem_map_limit must be on or off: {mml}')
    gts = g.get('gpu_timestamps', '')   # counter timestamps (nvn_gpu_ts.h): unset = the host's default (segment), segment = the GPU start / end of the segment holding the report, submission = one time per submission
    if gts not in ('', 'submission', 'segment'): sys.exit(f'{g.id}: gpu_timestamps must be submission or segment: {gts}')
    rsub = ' '.join(g.get('romfs_substitute', '').split())   # damaged RomFS files (a .zs that is not a zstd stream) served as another image file (hle_fs.c img_serve; DM_ROMFS_SUBST overrides): <path>=<substitute path> ...
    if any(w.count('=') != 1 or w.startswith(('=', '/')) or w.endswith('=') or '=/' in w for w in rsub.split()): sys.exit(f'{g.id}: romfs_substitute takes <path>=<substitute path> pairs, RomFS paths without a leading /: {rsub}')
    om = g.get('op_mode', 'console')   # the operation mode reported at start (hle_oe.c dm_opmode; DM_OPMODE overrides): console = docked, handheld = touch screen in use (Super Mario Galaxy's pointer)
    if om not in ('console', 'handheld'): sys.exit(f'{g.id}: op_mode must be console or handheld: {om}')
    if pl == 'touch' and om != 'handheld': sys.exit(f'{g.id}: pad_layout touch needs op_mode handheld (the touch screen reaches the game only in handheld mode)')
    pm = g.get('perf_mode', 'follow')   # the performance mode reported (hle_oe.c): follow = the operation mode's (Boost docked, Normal handheld), boost = Boost always
    if pm not in ('follow', 'boost'): sys.exit(f'{g.id}: perf_mode must be follow or boost: {pm}')
    dmo_raw = g.get('depth_mode', '')   # PEANUTS: stated (gl / zero) or not, for the first launch's shader parts (vka_pso.c pcl_open: 0 not stated, 1 gl, 2 zero)
    dmo = dmo_raw or 'gl'   # the NVN depth mode the game sets, for the pipeline archive made offline (packer/pso_offline.py; the host follows the game at run time): gl / zero
    if dmo not in ('gl', 'zero'): sys.exit(f'{g.id}: depth_mode must be gl or zero: {dmo}')
    wfn = []   # window size getters, one row per main build: <main build ID> <width fn> <height fn> <the game's own WxH> (loader.c window_apply; DM_WINDOW_SIZE=WxH sets the size, unset = the game's own)
    if g.get('window_fn', ''):
        for r in g.values('window_fn'):
            if len(r) != 4 or not re.fullmatch(r'[0-9a-f]{32}', r[0]) or not all(re.fullmatch(r'0x[0-9a-fA-F]+', x) for x in r[1:3]) or not re.fullmatch(r'\d{1,5}x\d{1,5}', r[3]):
                sys.exit(f"{g.id}: window_fn takes <main build ID (32 hex)> <width function offset> <height function offset> <the game's own WxH>: {r}")
            w, h = map(int, r[3].split('x'))
            if not (0 < w < 65536 and 0 < h < 65536): sys.exit(f'{g.id}: window_fn size must be 1..65535 each: {r[3]}')
            wfn.append('{' + q(r[0]) + f', {r[1]}, {r[2]}, {w}, {h}' + '}')
    # fps_decouple sead: the game's speed follows its measured frame rate through sead's frame-rate controller, which the rewriter gates in main only for a profile with this key (packer/nso_code.py sead_find,
    # hle_fpslock.c sead_rate; pack_android.py build_rows keys it), and the Android launcher (build.gradle decoupleOf: a frame limit with presentation on the host's tick); a build's own place is an OBS row of its patches.py
    for r in g.values('fps_decouple') if g.get('fps_decouple', '') else []:
        if r != ['sead']: sys.exit(f"{g.id}: fps_decouple takes sead (the rewriter finds the controller; a build's own place is an OBS row of the profile's patches.py): {r}")
    # fps_steps: the game's framework runs a whole number of fixed steps each frame and presents at that many vsyncs; the frame rate cap holds 60, 30 or 20 through it (hle_fpslock.c
    # steps_tick). One row per main build: <main build ID> <global offset> <member offsets to the framework, comma-separated, or -> <mode field> <step count field>: the framework is at
    # [main + global], then [that + each member]
    fst = []
    for r in g.values('fps_steps') if g.get('fps_steps', '') else []:
        offs = r[2].split(',') if len(r) == 5 and r[2] != '-' else []
        if len(r) != 5 or not re.fullmatch(r'[0-9a-f]{32}', r[0]) or not all(re.fullmatch(r'0x[0-9a-fA-F]+', x) for x in [r[1], r[3], r[4], *offs]) or len(offs) > 3:
            sys.exit(f"{g.id}: fps_steps takes <main build ID (32 hex)> <global offset> <member offsets, comma-separated (at most 3), or -> <mode field> <step count field>: {r}")
        fst.append('{' + q(r[0]) + f', {r[1]}, {r[3]}, {r[4]}, {len(offs)}, ' + '{' + (', '.join(offs) or '0') + '}}')
    drs = []   # the dynamic resolution controller's places, one row per main build: <main build ID> <params probe> <pick> <budget load> <preset flag> (probe.c drs_install)
    for r in g.values('drs_ctl') if g.get('drs_ctl', '') else []:
        if len(r) != 5 or not re.fullmatch(r'[0-9a-f]{32}', r[0]) or not all(re.fullmatch(r'0x[0-9a-fA-F]+', x) for x in r[1:]):
            sys.exit(f"{g.id}: drs_ctl takes <main build ID (32 hex)> <parameter object probe> <pick> <budget load> <preset flag> (offsets): {r}")
        drs.append('{' + q(r[0]) + ', ' + ', '.join(r[1:]) + '}')
    # Game resolution by the Switch 2 graphics scale (the Android launcher, build.gradle resolutionOf; the host reads DM_GRAPHICS_SCALE and DM_OPMODE, nothing is generated):
    # <the launcher's choice: WxH or original> <scale 0|1|2> <console|handheld>, for a game that sizes its scenes by the scale rather than its window
    if g.get('graphics_scale', ''):
        seen = set()
        for r in g.values('graphics_scale'):
            if len(r) != 3 or not re.fullmatch(r'\d{1,5}x\d{1,5}|original', r[0]) or r[1] not in ('0', '1', '2') or r[2] not in ('console', 'handheld') or r[0] in seen:
                sys.exit(f'{g.id}: graphics_scale takes <WxH | original> <scale 0|1|2> <console | handheld>, one row per choice: {r}')
            seen.add(r[0])
        if wfn: sys.exit(f'{g.id}: graphics_scale and window_fn are two levers for one setting: keep one')
    # Depth-only mesh prepass draws of mesh modules Qualcomm's driver draws wrong (vka_draw.c mesh_cut; a workaround, cause open: rendering.md "Depth-only mesh prepass
    # drawn as spikes on Qualcomm's driver"): one row per pair, <prepass mesh shader key> <colour pass mesh shader key> [<map>], 16 hex digits each. The map says where the
    # colour mesh module writes what the prepass mesh module writes: <prepass location>:<colour location>,... (locations 0-14; "-": none of them). The prepass is then
    # drawn with the colour mesh module and its own pixel shader, those inputs moved and the others (0, 0, 0, 1). Without a map it is skipped and EQUAL drawn as LEQUAL
    mpc = []
    for r in g.values('mesh_prepass_cut'):
        if len(r) not in (2, 3) or not all(re.fullmatch(r'[0-9a-f]{16}', x) for x in r[:2]) or r[0] == r[1]:
            sys.exit(f'{g.id}: mesh_prepass_cut takes <prepass mesh shader key> <colour pass mesh shader key> [<map>], two different keys of 16 lowercase hex digits: {r}')
        m, has = (1 << 64) - 1, 0
        if len(r) == 3:
            has = 1
            for it in ([] if r[2] == '-' else r[2].split(',')):
                a = re.fullmatch(r'(\d+):(\d+)', it)
                if not a or not all(0 <= int(x) <= 14 for x in a.groups()) or (m >> 4 * int(a[1]) & 15) != 15 or any((m >> 4 * k & 15) == int(a[2]) for k in range(15)):
                    sys.exit(f'{g.id}: mesh_prepass_cut: a map is <prepass location>:<colour location>,... (0-14, each location once on either side) or -: {r}')
                m = m & ~(15 << 4 * int(a[1])) | int(a[2]) << 4 * int(a[1])
        mpc.append(f'{{0x{r[0]}ull, 0x{r[1]}ull, 0x{m:016x}ull, {has}}}')
    if len(mpc) > 64: sys.exit(f'{g.id}: mesh_prepass_cut: at most 64 pairs')
    vegetation = []
    for row in g.values('mesh_vegetation_cut'):
        if len(row) != 2 or not all(re.fullmatch(r'[0-9a-f]{16}', key) for key in row) or row[0] == row[1]:
            sys.exit(f'{g.id}: mesh_vegetation_cut takes two different mesh shader keys: {row}')
        vegetation.extend(row)
    if len(vegetation) > 128 or len(vegetation) != len(set(vegetation)):
        sys.exit(f'{g.id}: mesh_vegetation_cut: at most 64 pairs, with unique keys')
    for r in g.values('option'):
        if len(r) < 3 or not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', r[0]) or not r[1].strip() or not r[2].strip():
            sys.exit(f'{g.id}: option takes <ENV name> <label> <one-line description> [restart|live] [implies=<ENV>] [needs=<marker>]: {r}')
        for col in r[3:]:
            for tok in col.split():
                if tok in ('restart', 'live'):
                    pass
                elif tok.startswith('implies='):
                    imp = tok.split('=', 1)[1]
                    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', imp):
                        sys.exit(f'{g.id}: option implies takes an environment variable name: {tok}')
                elif tok.startswith('needs='):
                    mk = tok.split('=', 1)[1]
                    if not re.fullmatch(r'[A-Za-z0-9_]+', mk):
                        sys.exit(f'{g.id}: option needs takes a fixup marker: {tok}')
                elif tok.startswith('group='):   # PEANUTS: option groups (one radio choice)
                    if not re.fullmatch(r'[a-z0-9_]+', tok.split('=', 1)[1]):
                        sys.exit(f'{g.id}: option group takes a lowercase name ([a-z0-9_]): {tok}')
                else:
                    sys.exit(f'{g.id}: option unknown attribute (expected restart|live, implies=<ENV>, needs=<marker>, group=<name>): {tok}')
    option_names = {r[0]: r for r in g.values('option')}
    # PEANUTS begin: option groups. `option_group <name> <label> <description>` titles the options whose row says group=<name>: the launcher shows them as one
    # radio choice (Default, then each member), so at most one member is on. A member is a restart option without implies= (nothing else can turn it on).
    def opt_attrs(r): return ' '.join(r[3:]).split()
    option_group = {r[0]: next((t.split('=', 1)[1] for t in opt_attrs(r) if t.startswith('group=')), None) for r in g.values('option')}
    groups = {}
    for r in g.values('option_group'):
        if len(r) != 3 or not re.fullmatch(r'[a-z0-9_]+', r[0]) or not r[1].strip() or not r[2].strip() or r[0] in groups:
            sys.exit(f'{g.id}: option_group takes a unique <name> ([a-z0-9_]) <label> <one-line description>: {r}')
        groups[r[0]] = r
    for env, grp in option_group.items():
        if grp is None: continue
        if grp not in groups: sys.exit(f'{g.id}: option {env} names group {grp} without an option_group row')
        if 'live' in opt_attrs(option_names[env]) or any(t.startswith('implies=') for t in opt_attrs(option_names[env])):
            sys.exit(f'{g.id}: option {env} in group {grp} must be a restart option without implies=')
    for r in g.values('option'):
        imp = next((t.split('=', 1)[1] for t in opt_attrs(r) if t.startswith('implies=')), None)
        if imp and option_group.get(imp): sys.exit(f'{g.id}: option {r[0]} implies {imp}, a member of group {option_group[imp]}')
    for name in groups:
        if sum(1 for v in option_group.values() if v == name) < 2: sys.exit(f'{g.id}: option_group {name} needs at least two options')
        if sum(1 for v in option_group.values() if v == name) > 15: sys.exit(f'{g.id}: option_group {name}: at most 15 options (the in-game panel\'s radio buttons, SidePanel ID_OPT_GROUP)')
    if len(groups) > 16: sys.exit(f'{g.id}: at most 16 option_group rows (SidePanel ID_OPT_GROUP)')
    option_words = {}
    # PEANUTS end
    option_sites = set()
    mains = {b.get('main') for b in g.builds().values()}
    for r in g.values('option_patch'):
        if len(r) != 5 or r[0] not in option_names or r[1] not in mains or not re.fullmatch(r'0x[0-9a-f]+', r[2]) or int(r[2], 16) % 4 or not all(re.fullmatch(r'[0-9a-f]{8}', x) for x in r[3:]):
            sys.exit(f'{g.id}: option_patch takes <option ENV> <registered main build> <aligned 0xoffset> <expected LE word> <replacement LE word>: {r}')
        if 'live' in ' '.join(option_names[r[0]][3:]).split():
            sys.exit(f'{g.id}: option_patch requires a restart option: {r[0]}')
        site = (r[1], int(r[2], 16))
        if site in option_sites:
            # PEANUTS: options of one group may patch the same word (only one is ever on), with the same expected word; never one option twice
            prev = option_words[site]
            if not (option_group[r[0]] and all(option_group[e] == option_group[r[0]] for e, _ in prev) and all(e != r[0] and x == r[3] for e, x in prev)):
                sys.exit(f'{g.id}: option_patch repeats a main code word: {r}')
        option_sites.add(site)
        option_words.setdefault(site, []).append((r[0], r[3]))   # PEANUTS
    if len(option_sites) > 128:
        sys.exit(f'{g.id}: option_patch: at most 128 code words')
    # Shaders whose subgroup operations run as subgroups of one invocation on Qualcomm's own driver even where the device has them (vka_shader.c single_lane, one_lane_forced;
    # a workaround, Android): one key per row
    sol = []
    for r in g.values('subgroup_one_lane'):
        if len(r) != 1 or not re.fullmatch(r'[0-9a-f]{16}', r[0]): sys.exit(f'{g.id}: subgroup_one_lane takes one shader key of 16 lowercase hex digits: {r}')
        sol.append(f'0x{r[0]}ull')
    if len(sol) > 16: sys.exit(f'{g.id}: subgroup_one_lane: at most 16 keys')
    # Pixel shader inputs interpolated at the centroid on Turnip in single-sample passes (vka_pso.c pstate_fill, vka_shader.c centroid_input): key, location per row
    cin = []
    for r in g.values('centroid_input'):
        if len(r) != 2 or not re.fullmatch(r'[0-9a-f]{16}', r[0]) or not re.fullmatch(r'[0-9]|[1-2][0-9]|3[01]', r[1]):
            sys.exit(f'{g.id}: centroid_input takes a pixel shader key of 16 lowercase hex digits and an input location 0 to 31: {r}')
        if any(c == f'0x{r[0]}ull' for c in cin[::2]): sys.exit(f'{g.id}: centroid_input: one row per shader key: {r[0]}')
        cin += [f'0x{r[0]}ull', r[1]]
    if len(cin) > 16: sys.exit(f'{g.id}: centroid_input: at most 8 rows')
    # Pixel shaders after whose draws Turnip ends a render pass with a D16 depth target and no colour target (vka_draw.c d16_pass_end): one key per row
    dpe = []
    for r in g.values('d16_pass_end'):
        if len(r) != 1 or not re.fullmatch(r'[0-9a-f]{16}', r[0]): sys.exit(f'{g.id}: d16_pass_end takes one pixel shader key of 16 lowercase hex digits: {r}')
        dpe.append(f'0x{r[0]}ull')
    if len(dpe) > 8 or len(dpe) != len(set(dpe)): sys.exit(f'{g.id}: d16_pass_end: at most 8 keys, each once')
    asp = g.get('address_space', '0')   # the NPDM's address space type (META +0xc bits 1-3: 1 = 36-bit, 3 = 39-bit): 39 gives the alias region the Switch's 64 GB (engine/host/guest_layout.h)
    if asp not in ('0', '36', '39'): sys.exit(f'{g.id}: address_space must be 36 or 39 (the NPDM\'s address space type): {asp}')
    if g.values('device_api'):   # retired: the NVN API version nvnDeviceGetInteger reports follows the game's SDK for every game (nvn_device.c nvn_api)
        sys.exit(f"{g.id}: device_api is retired: the NVN API version follows the game's SDK for every game (nvn_device.c nvn_api; DM_NVN_API overrides it for a test)")
    # The default-gate epoch the game was checked at (peanuts-docs/development/development.md "Default gates"): below a default gate's epoch it keeps that switch's old default; 0 without the row
    base = g.values('baseline')
    if len(base) > 1 or base and (len(base[0]) != 1 or not re.fullmatch(r'0|[1-9][0-9]{0,5}', base[0][0])):
        sys.exit(f'{g.id}: baseline takes one row with one epoch, a whole number from 0: {base}')
    baseline = int(base[0][0]) if base else 0
    if baseline:   # PEANUTS: the epochs a baseline may take (packer/env_switches.py window(): from the newest retired epoch to the newest epoch)
        sys.path.insert(0, str(HERE.parent / 'packer'))
        import env_switches
        lo, hi = env_switches.window()
        if not lo <= baseline <= hi:
            sys.exit(f'{g.id}: baseline {baseline}: outside the epochs {lo} to {hi} of peanuts-docs/reference/env_switches.tsv and peanuts-docs/reference/env_gates_retired.tsv'
                     ' (above the newest epoch it needs a newer app; below the newest retired one the old defaults it keeps are gone)')
    src = f'games/{g.id}' if g.dir.parent == HERE else str(g.dir)
    L = [f'// Generated by games/game.py from {src}/game.tsv; do not edit',
         '#pragma once',
         f'#define DM_GAME_ID {q(g.id)}',
         f'#define DM_GAME_NAME {q(g.get("name"))}',
         f'#define DM_GAME_PROGRAM_ID 0x{int(g.get("program_id"), 16):016X}ull',
         f'#define DM_GAME_MODULES {{{", ".join(map(q, mods))}}}',
         f'#define DM_GAME_NMOD {len(mods)}',
         f'#define DM_GAME_ROMFS_MARKER {q(g.get("romfs_marker"))}',
         f'#define DM_GAME_MEM_RESERVE {g.int("mem_reserve"):#x}ull',
         f'#define DM_GAME_MEM_ALIAS {g.int("mem_alias"):#x}ull',
         f'#define DM_GAME_MEM_STACK {g.int("mem_stack"):#x}ull',
         f'#define DM_GAME_APP_POOL {g.int("app_pool"):#x}ull',
         f'#define DM_GAME_MEM_USED {int(g.get("mem_used", "0x4000000"), 0):#x}ull',   # used memory reported beside the heap (hle_svc.c GetInfo UsedMemorySize)
         f'#define DM_GAME_ADDRESS_SPACE {int(asp)}u',   # the NPDM's address space type (0 = not stated): 39 = the Switch's 64 GB alias region (hle_svc.c, guest_layout.h)
         f'#define DM_GAME_SYS_RESOURCE {int(g.get("sys_resource", "0x2000000"), 0):#x}ull',   # the NPDM's system resource size (hle_svc.c GetInfo TotalSystemResourceSize; 0 = no virtual address memory)
         f'#define DM_GAME_ARGS {q(g.get("game_args", ""))}',   # game arguments when the command line gives none (main.c; Octopath Traveler 0: Unreal's -SwitchVirtualAddressSpaceSize=)
         f'#define DM_GAME_ENV {q(g.get("game_env", ""))}',   # KEY=VALUE pairs getenv answers (hle_os.c; Absolum: .NET's DOTNET_GCRegionRange)
         f'#define DM_GAME_FASTBOOT_ENV {q(g.get("fastboot_env", ""))}',   # KEY=VALUE host switches DM_FASTBOOT=1 sets for a test run (main.c fastboot_apply; the environment and env.txt win)
         f'#define DM_GAME_DEVTOOLS {q(g.get("devtools", ""))}',   # the dev tools' build and code offsets for this game (probe.c devrow: DM_TELEPORT, DM_POSE_SET / _GET)
         f'#define DM_GAME_MEM_MAP_LIMIT {int(mml == "on")}',
         f'#define DM_GAME_STDALLOC_CAP {int(g.get("stdalloc_cap", "0"), 0):#x}ull',   # StandardAllocator's address space with virtual address memory (hle_svc.c); 0 = what the alias region has room for
         f'#define DM_GAME_DISPLAY_VERSIONS {vers}',
         f'#define DM_GAME_PRESENT_DISPLAY {int(pi == "display")}',
         f'#define DM_GAME_CORE_PREEMPT {3 if cp == "lock_run" else 2 if cp == "lock" else int(cp == "on")}',   # PEANUTS: lock = DM_CORE_PREEMPT=lock (hle_thread.c), lock_run the same for the whole run
         f'#define DM_GAME_ALLOC_BIG_ALIGN {int(aba == "on")}',
         f'#define DM_GAME_FPS_TARGET {int(ft)}',
         f'#define DM_GAME_FPS_HOLD {int(fh == "on")}',
         f'#define DM_GAME_FPS_LIMIT {int(fl)}',
         f'#define DM_GAME_UE_TEXTURE_POOL {int(utp)}',
         f'#define DM_GAME_UE_FPS_CVAR {q(ufc)}',
         f'#define DM_GAME_PRESENT_SNAP {int(ps == "on")}',
         f'#define DM_GAME_PSO_MTL4 {int(p4 == "on")}',
         f'#define DM_GAME_ENC_THREAD {HOST_ON_VALUE[et]}',   # nvn_rec.h: 0 not set (the host's default, on), 1 on, 2 off
         f'#define DM_GAME_PAD_LAYOUT {("simple", "full", "touch").index(pl)}',
         f'#define DM_GAME_OPMODE {int(om == "console")}',
         f'#define DM_GAME_PERF_BOOST {int(pm == "boost")}',
         f'#define DM_GAME_TEX_FLUSH_UPLOAD {int(tfu == "on")}',
         f'#define DM_GAME_SHADER_KEY_SKIP_OFF {sko:#x}', f'#define DM_GAME_SHADER_KEY_SKIP_LEN {skl:#x}',
         f'#define DM_GAME_RENDER_COND {int(rcd == "on")}',
         f'#define DM_GAME_TEX_DIRTY_UPLOAD {int(tdu == "on")}',
         f'#define DM_GAME_TEX_SOFT {int(tsf == "on")}',
         f'#define DM_GAME_GPU_TS_SEGMENT {GPU_TS_VALUE[gts]}',   # nvn_gpu_ts.h: 0 not set (the host's default, segment), 1 segment, 2 submission
         f'#define DM_GAME_VCONV_RANGE {HOST_ON_VALUE[vcr]}',   # nvn_mtl.m vc_on: 0 not set (the host's default, on), 1 on, 2 off
         f'#define DM_GAME_AVC_LOW_LATENCY {int(avl == "on")}',   # PEANUTS
         f'#define DM_GAME_AUDIO_CLOCK_OWN {int(auc == "own")}',   # PEANUTS
         f'#define DM_GAME_DEPTH_MODE {1 if dmo_raw == "gl" else 2 if dmo_raw == "zero" else 0}',   # PEANUTS: vka_pso.c pcl_open
         f'#define DM_GAME_IKB_APPEAR_DELAY {int(ikbd)}',   # PEANUTS
         f'#define DM_GAME_IKB_WORD_GUARD {1 if ikbwg == "on" else 0}',   # PEANUTS
         f'#define DM_GAME_BASELINE {baseline}u',   # PEANUTS: the default-gate epoch (vka_ctl.c gate_default)
         f'#define DM_GAME_IMAGE_RAW32 {int(ir32 == "on")}',   # PEANUTS
         f'#define DM_GAME_MOVIE_NV12_COLORSPACE {int(mncs)}',   # PEANUTS
         f'#define DM_GAME_SPARSE_PLAIN_ALL {SPARSE_PLAIN_VALUE[spa]}',   # PEANUTS: vka_sparse_plain.h: 0 not set (the replay's default, on), 1 on, 2 off
         f'#define DM_GAME_PUSH_DESC_QCOM_OLD_OFF {int(pdq == "off")}',   # PEANUTS: push_desc_qcom_old (0 = push descriptors on, as on every other driver)
         f'#define DM_GAME_SB_GW {int(sbg == "on")}',   # PEANUTS: sb_gw as written (the replay no longer reads it: vka_draw.c stage_writes)
         f'#define DM_GAME_MEM_FILEBACK {int(mfb == "on")}',
         f'#define DM_GAME_POOL_GIVEBACK_ASYNC {int(pgb == "async")}',
         f'#define DM_GAME_GUEST_MIN_IMAGES {int(gmi)}',   # PEANUTS: guest_min_images (0 = the host's 3: vka_guest.c)
         f'#define DM_GAME_TBUF_COPY_OFF {int(tbc == "off")}',   # PEANUTS: tbuf_copy (0 = copy read-only texel buffers <= 1 MiB, as before; 1 = view in place where aligned)
         f'#define DM_GAME_ROMFS_SUBST {q(rsub)}',
         f'#define DM_GAME_WINDOW_FN {{{", ".join(wfn) or "{\"\", 0, 0, 0, 0}"}}}', f'#define DM_GAME_NWINDOW_FN {len(wfn)}',
         '#define DM_GAME_SUBGROUP_ONE_LANE {' + (', '.join(sol) or '0') + '}', f'#define DM_GAME_NSUBGROUP_ONE_LANE {len(sol)}',
         '#define DM_GAME_MESH_VEGETATION_CUT {' + (', '.join(f'0x{k}ull' for k in vegetation) or '0') + '}',
         f'#define DM_GAME_NMESH_VEGETATION_CUT {len(vegetation)}',
         '#define DM_GAME_MESH_PREPASS_CUT {' + (', '.join(mpc) or '{0, 0, 0, 0}') + '}', f'#define DM_GAME_NMESH_PREPASS_CUT {len(mpc)}',

         '#define DM_GAME_FPS_STEPS {' + (', '.join(fst) or '{"", 0, 0, 0, 0, {0}}') + '}', f'#define DM_GAME_NFPS_STEPS {len(fst)}',
         f'#define DM_GAME_DRS_CTL {{{", ".join(drs) or "{\"\", 0, 0, 0, 0}"}}}', f'#define DM_GAME_NDRS_CTL {len(drs)}',
         '#define DM_GAME_CENTROID_INPUT {' + (', '.join(cin) or '0') + '}', f'#define DM_GAME_NCENTROID_INPUT {len(cin)}',   # key, location pairs: two words a row
         '#define DM_GAME_D16_PASS_END {' + (', '.join(dpe) or '0') + '}', f'#define DM_GAME_ND16_PASS_END {len(dpe)}',
         '']
    return '\n'.join(L)


SEED = 'vk_prewarm.bin'   # the profile's prewarm seed list (engine/gfx/vk_android/vka_pwlist.h; made by packer/vk_prewarm.py)
def seed_header(g):   # vk_prewarm_seed.h: the seed's bytes for vka_pso.c (none: length 0)
    p = g.dir / SEED
    b = p.read_bytes() if p.is_file() else b''
    L = [f'// Generated by games/game.py seed from {g.id}/{SEED} ({len(b)} bytes): the prewarm seed list (engine/gfx/vk_android/vka_pwlist.h). Do not edit', '#include <stddef.h>',
         f'static const unsigned char dm_vk_prewarm_seed[{max(len(b), 1)}] __attribute__((aligned(8))) = {{']
    for i in range(0, len(b), 32): L.append(''.join(f'{x},' for x in b[i:i + 32]))
    if not b: L.append('0')
    L += ['};', f'static const size_t dm_vk_prewarm_seed_len = {len(b)};', '']
    return '\n'.join(L)


def write_if_changed(out, text):   # written only when it changes: make runs this every time (the profile folder can change under the same GAME), and an unchanged header must not rebuild the host
    out = Path(out); out.parent.mkdir(parents=True, exist_ok=True)
    if not (out.exists() and out.read_text() == text):
        tmp = out.with_name(out.name + '.tmp'); tmp.write_text(text); tmp.replace(out)


if __name__ == '__main__':
    a = sys.argv[1:]
    if a == ['list']:
        for g in all_games(): print(f'{g.id}\t{g.title_id:016X}\t{g.get("name", "")}')
    elif len(a) == 3 and a[0] == 'header':
        write_if_changed(a[2], header(load(a[1])))
    elif len(a) == 3 and a[0] == 'seed':
        write_if_changed(a[2], seed_header(load(a[1])))
    elif len(a) == 2 and a[0] == 'dir':
        print(load(a[1]).dir)
    elif len(a) == 3 and a[0] == 'link':   # link → the profile folder (replaced when it points elsewhere)
        d, ln = load(a[1]).dir, Path(a[2]); ln.parent.mkdir(parents=True, exist_ok=True)
        if not (ln.is_symlink() and Path(os.readlink(ln)) == d):
            if ln.is_symlink() or ln.exists(): ln.unlink()
            ln.symlink_to(d)
    elif len(a) in (2, 3):
        print(load(a[0]).get(*a[1:]))
    else:
        sys.exit(__doc__ or 'usage: game.py list | game.py <id> <key> [<default>] | game.py header <id> <out.h> | game.py seed <id> <out.h> | game.py dir <id> | game.py link <id> <link>')
