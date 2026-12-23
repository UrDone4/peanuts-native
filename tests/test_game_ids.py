"""scripts/check_game_ids.py and game_levels.py on this tree: the scanner's rules, and every game gets exactly one level (peanuts-docs/project/ARCHITECTURE.md)."""
import subprocess
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / 'scripts'))
import check_game_ids  # noqa: E402


class GameIds(unittest.TestCase):
    def test_tree_scan_runs(self):
        # the tree-wide --new check is a non-blocking CI step for one release (ARCHITECTURE.md, "Guardrails"); here only that it runs
        r = subprocess.run([sys.executable, str(REPO / 'scripts/check_game_ids.py'), '--new'], cwd=REPO, capture_output=True, text=True)
        self.assertIn(r.returncode, (0, 1), r.stderr)

    def test_comment_and_system_ids_are_not_findings(self):
        lines = [(1, '# 0100ABCD00010000 a comment'), (2, 'x = "0100000000000802"'), (3, 'y = "0100ABCD00010000"'),
                 (4, 'z = 1  # 0100ABCD00030000 trailing comment'), (5, 'w = "01000000000000AB0"')]
        got = [(n, i) for _, n, i, _, _ in check_game_ids.ids_in('packer/x.py', lines, {})]
        self.assertEqual(got, [(3, '0100ABCD00010000')])

    def test_tokenizer_cases(self):
        def hits(path, *lines): return [n for _, n, _, _, _ in check_game_ids.ids_in(path, list(enumerate(lines, 1)), {})]
        self.assertEqual(hits('x.c', '#define X 0x0100ABCD00010000ULL'), [1])   # a preprocessor line is code
        self.assertEqual(hits('x.c', '*p = 0x0100ABCD00010000;'), [1])
        self.assertEqual(hits('x.c', 'f("//"); g("0100ABCD00010000");'), [1])   # // inside a string is not a comment
        self.assertEqual(hits('x.c', 'int x; /* 0100ABCD00010000 */'), [])
        self.assertEqual(hits('x.c', '/* start', ' 0100ABCD00010000', 'end */ a("0100ABCD00020000");'), [3])
        self.assertEqual(hits('x.py', 'x = "a # b 0100ABCD00010000"'), [1])
        self.assertEqual(hits('x.py', '"""doc', '0100ABCD00010000', '"""', 'z = "0100ABCD00030000"'), [4])
        self.assertEqual(hits('CMakeLists.txt', '# 0100ABCD00010000'), [])
        self.assertEqual(hits('x.py', 'b = "0123456789abcdef"'), [])   # a hash that is no profile's build
        self.assertEqual([i for _, _, i, _, _ in check_game_ids.ids_in('x.py', [(1, 'b = "0123456789abcdef"')],
                                                                         {'0123456789abcdef0123456789abcdef': '0100ABCD00010000'})], ['0123456789abcdef'])

    def test_allowlist_loads(self):
        keep = check_game_ids.load_allowlist(REPO)
        self.assertTrue(keep)
        self.assertTrue(all(len(k) == 2 for k in keep))

    def test_shared_paths(self):
        self.assertTrue(check_game_ids.is_shared('engine/host/hle_fs.c'))
        self.assertTrue(check_game_ids.is_shared('app/src/main/java/dev/peanuts/X.java'))
        for p in ('engine/host/tests/t_x.c', 'packer/docs_patches.py', 'games/0100ABCD00010000/patches.py', 'third_party/zstd/zstd.c', 'engine/gfx/nvn/nvn_mtl.m',
                  'peanuts-docs/reference/rendering.md', 'tests/test_x.py'):
            self.assertFalse(check_game_ids.is_shared(p), p)


class GameLevels(unittest.TestCase):
    def test_every_row_classified(self):
        # P2 (ARCHITECTURE.md): every DM_ option row and every profile code BINDING entry is choice/enhance, compat (a patch) or repair in docs_patches.py's ledgers, with the core
        # work that retires a repair; the repair count is only reported (target 0, not enforced yet), the compat count apart from it
        import game_levels
        rows, unclassified = game_levels.levels(REPO)
        self.assertEqual(unclassified, [], '\n'.join(unclassified))
        print(f"\nrepair rows: {sum(r['repair_rows'] for r in rows)} profile code, {sum(r['option_repairs'] for r in rows)} option rows (target 0); "
              f"compat rows: {sum(r['compat_rows'] for r in rows)}", file=sys.stderr)

    def test_ledger_reads_patch_tables(self):
        # the BINDING entries of patches.py (read without running it) and of patches.tsv's binding rows are ledgered alike
        import tempfile
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'patches.py').write_text("BINDING = [{'what': 'a', 'purpose': 'race'}]\nCUTS = {}\n")
            Path(d, 'patches.tsv').write_text("format\t1\nbinding\twhat=b\tnow=build\tgoal=game\tpurpose=frame rate\twhy=c\n")
            Path(d, 'game.tsv').write_text("option\tDM_X\tLabel\tText.\trestart\noption\tNOT_DM\tL\tT.\nrecommend\tany\tpso_async=off\tupscaler=fsr1\n")
            self.assertEqual(docs_patches.binding_whats(d), ['a', 'b'])
            self.assertEqual(docs_patches.profile_option_rows(d), ['DM_X', 'pso_async=off'])
            g = Path(d, 'games/0100ABCD00010000'); g.mkdir(parents=True)
            for f in ('patches.py', 'game.tsv'): Path(d, f).rename(g / f)
            errs = docs_patches.ledger_errors(d)   # an unlisted row fails; so does every entry whose row is not in this tree
            self.assertIn("games/0100ABCD00010000: option row 'DM_X' has no docs_patches.py OPTION_LEDGER entry (choice or repair)", errs)
            self.assertIn("games/0100ABCD00010000: BINDING entry 'a' has no docs_patches.py PATCH_LEDGER entry (enhance, compat or repair)", errs)
            self.assertTrue(any('PATCH_LEDGER: games/0100ACD0163D0000 has no BINDING entry' in e for e in errs))

    def test_ledger_class_rules(self):
        # compat (a patch of the game's own defect) needs its why and has no retire; a repair needs its retire; compat is a patch class only, not an option row's
        import tempfile
        from unittest import mock
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches
        tid = '0100ABCD00010000'
        with tempfile.TemporaryDirectory() as d:
            g = Path(d, 'games', tid); g.mkdir(parents=True)
            Path(g, 'game.tsv').write_text("option\tDM_X\tLabel\tText.\trestart\n")
            Path(g, 'patches.tsv').write_text("format\t1\nbinding\twhat=a\tnow=build\tgoal=game\tpurpose=race\twhy=c\n")
            def errs(patch, option={'class': 'choice', 'what': 'w', 'why': 'y'}):
                with mock.patch.object(docs_patches, 'PATCH_LEDGER', [(tid, 'a', patch)]), mock.patch.object(docs_patches, 'OPTION_LEDGER', [(tid, 'DM_X', option)]):
                    return [e for e in docs_patches.ledger_errors(d) if tid in e]
            self.assertEqual(errs({'class': 'compat', 'why': 'the game reads a handle it never checks'}), [])
            self.assertEqual(errs({'class': 'repair', 'why': 'y', 'retire': 'host: the work'}), [])
            self.assertEqual(errs({'class': 'enhance', 'why': '60 fps'}), [])
            self.assertTrue(any('compat' in e and 'no retire' in e for e in errs({'class': 'compat', 'why': 'y', 'retire': 'host: the work'})))
            self.assertTrue(any('not {class (enhance, compat or repair)' in e for e in errs({'class': 'compat'})))
            self.assertTrue(any('not {class' in e for e in errs({'class': 'compat', 'why': ''})))
            self.assertTrue(any('not {class' in e for e in errs({'class': 'repair', 'why': 'y'})))
            self.assertTrue(any('OPTION_LEDGER' in e and 'not {class (choice or repair)' in e for e in errs({'class': 'enhance', 'why': 'y'}, {'class': 'compat', 'what': 'w', 'why': 'y'})))

    def test_ledger_compat_rows(self):
        # the owner's 2026-12-07 reclassification: the three race rows shown to be the game's own bugs are compat. Digimon's deciding check (2026-12-08):
        # its waiting thread and workers span cores and it still stops with the core lock held, so it is compat too, with the masks in its 'why'
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches
        cls = {t: e['class'] for t, _, e in docs_patches.PATCH_LEDGER}
        for tid in ('010038B015560000', '01006BB00C6F0000', '01008DB008C2C000', '010062E01FE0C000'): self.assertEqual(cls[tid], 'compat', tid)
        digimon = next(e for t, _, e in docs_patches.PATCH_LEDGER if t == '010062E01FE0C000')
        self.assertNotIn('retire', digimon)
        for k in ('mask 0x1', 'mask 0x4', 'mask 0x7', 'DM_CORE_PREEMPT=lock'): self.assertIn(k, digimon['why'])
        self.assertFalse(any("every game's default" in e.get('retire', '') for _, _, e in docs_patches.PATCH_LEDGER))

    def test_player_setting_defaults_are_not_core_gaps(self):
        # present_snap and pso_mtl4 only set the default of an Apple launcher setting (removed with it), a trade-off per game: not core gaps.
        # enc_thread and vconv_range stay in the gap list: the host's default for every game since 0.1.11, the keys still force the old path where a profile sets them off
        import game_levels
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches
        gaps = game_levels.core_gap_keys()
        for k in ('present_snap', 'pso_mtl4'): self.assertNotIn(k, gaps)
        for k in ('enc_thread', 'vconv_range', 'tbuf_copy', 'render_cond'): self.assertIn(k, gaps)
        # core_preempt lock guards Xenoblade's own cross-core race (its core masks: the crashing thread is alone on core 2), which no scheduling of one core retires: compat, not a gap.
        # lock_run guards a race between threads of one core, which Horizon never runs at once: a host gap (Super Mario Galaxy)
        cp = {v: b for k, v, b in docs_patches.SWITCH_BINDING if k == 'core_preempt'}
        self.assertEqual({v: b['goal'] for v, b in cp.items()}, {'lock': 'game', 'lock_run': 'host'})
        self.assertIn('core_preempt', gaps)
        for k in ('mask 0x1', 'mask 0x2', 'mask 0x4', 'DM_CORE_PREEMPT=lock', 'compat'): self.assertIn(k, cp['lock']['why'])
        self.assertIs(docs_patches.classify(docs_patches.SWITCH_BINDING, 'core_preempt', 'lock_run'), cp['lock_run'])   # its row comes before lock's, which is its prefix

    def test_tsb_rows_retired_for_the_rule(self):   # the rewriter's Unity 2018 rule runs on every Unity 2018 module: no profile lists the loads, the test keeps the list
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches, game_levels, nso_match
        self.assertFalse([t for t, w, e in docs_patches.PATCH_LEDGER if w == 'ThreadedStreamBuffer load-acquires'])
        self.assertTrue((REPO / 'packer/tests/unity_tsb_listed.tsv').is_file())
        # each keeps only the check that the rule reaches it, `rule unity_tsb <the count of its retired rows>`: classed enhance, never repair, and no L1
        rows = {r['tid']: r for r in game_levels.levels(REPO)[0]}
        for tid, count in (('01003D200BAA2000', 131), ('0100CE4010AAC000', 8)):
            t = nso_match.read_patch_table(str(REPO / 'games' / tid / 'patches.tsv'))
            self.assertEqual(set(t), {'RULES', 'RULE_COUNTS', 'BINDING'}, tid)   # no cut rows
            self.assertEqual(t['RULE_COUNTS'], {'unity_tsb': count}, tid)
            (b,) = t['BINDING']
            self.assertEqual(next(e for x, w, e in docs_patches.PATCH_LEDGER if x == tid and w == b['what'])['class'], 'enhance', tid)
            self.assertEqual((rows[tid]['level'], rows[tid]['repair_rows'], rows[tid]['enhance_rows']), (0, 0, 1), tid)

    def test_task_ring_rows_retired_for_the_rule(self):   # the rewriter's ue3_task_ring rule makes Batman: Arkham Knight's task ring barriers: the profile keeps only the check
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches, nso_match
        tid = '0100ACD0163D0000'
        self.assertFalse([w for t, w, e in docs_patches.PATCH_LEDGER if t == tid and w == 'task ring push and pop barriers'])
        listed = [l.split('\t') for l in (REPO / 'packer/tests/ue3_task_ring_listed.tsv').read_text(encoding='utf-8').splitlines() if l and not l.startswith('#')]
        self.assertEqual(len(listed), 7)
        t = nso_match.read_patch_table(str(REPO / 'games' / tid / 'patches.tsv'))
        self.assertEqual(t['RULE_COUNTS'], {'ue3_task_ring': 3, 'ue3_gmalloc': 1})
        cut = {o for o, *_ in t.get('CUTS', {}).get(listed[0][1], [])}
        self.assertFalse(cut & {int(c[2], 16) for c in listed})   # no cut row of the ring's words
        self.assertEqual(cut, set())   # nor of the GMalloc setup's: the ue3_gmalloc rule makes it (test_gmalloc_cut_retired_for_the_rule)
        entry = next(e for x, w, e in docs_patches.PATCH_LEDGER if x == tid and w == 'task ring rule check: 3 sites')
        self.assertEqual(entry['class'], 'enhance')

    def test_gmalloc_cut_retired_for_the_rule(self):   # the rewriter's ue3_gmalloc rule cuts Batman: Arkham Knight's GMalloc setup: the profile keeps only the check
        sys.path.insert(0, str(REPO / 'packer'))
        import docs_patches, nso_match
        tid = '0100ACD0163D0000'
        self.assertFalse([w for t, w, e in docs_patches.PATCH_LEDGER if t == tid and 'GMalloc setup skipped' in w])
        t = nso_match.read_patch_table(str(REPO / 'games' / tid / 'patches.tsv'))
        self.assertEqual(t['RULE_COUNTS'], {'ue3_task_ring': 3, 'ue3_gmalloc': 1})
        self.assertNotIn(0x192ec14, {o for rows in t.get('CUTS', {}).values() for o, *_ in rows})   # no cut row of the setup's word: the rule makes it
        entry = next(e for x, w, e in docs_patches.PATCH_LEDGER if x == tid and w == 'GMalloc rule check: 1 setup')
        self.assertEqual(entry['class'], 'enhance')



    def test_every_profile_has_one_level(self):
        import game_levels
        rows, _ = game_levels.levels(REPO)
        self.assertEqual(len(rows), len(list((REPO / 'games').glob('*/game.tsv'))))
        for r in rows:
            self.assertIn(r['level'], (0, 1, 2, 3))
            if r['named_in']: self.assertEqual(r['level'], 3, r)
            elif r['patches']: self.assertEqual(r['level'], 2, r)
            elif r['core_gap'] or r['option_repairs'] or r['unclassified']: self.assertEqual(r['level'], 1, r)
            else: self.assertEqual(r['level'], 0, r)

    def test_choice_option_row_is_l0(self):
        # Trails in the Sky 2nd Chapter's only DM_ row is a player choice (OPTION_LEDGER choice, owner ruling): L0. Luigi's Mansion 3's recommend-any row is a repair again since 0.2.1 (#2573): L1
        import game_levels
        rows = {r['tid']: r for r in game_levels.levels(REPO)[0]}
        trails, lm3 = rows['01007A2027548000'], rows['0100DCA0064A6000']
        self.assertEqual((trails['options'], trails['option_choices'], trails['option_repairs'], trails['level']), (['DM_VK_PRESENT_TL_NO_PREWAIT'], 1, 0, 0))
        self.assertEqual((lm3['option_repairs'], lm3['level']), (1, 1))


if __name__ == '__main__':
    unittest.main()
