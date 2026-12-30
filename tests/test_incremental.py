"""Capacity and campaign control tests. No fixture can select a runtime path."""
from pathlib import Path
import sys
import unittest
import tempfile
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import dual_acceptance as accept
import census_stats
import phase_stats
import vram


def measured(a, b=100):
    return accept.repeatability([a, b, b, a, b, a, a, b] * 2)


class Gates(unittest.TestCase):
    def test_exact_threshold_and_regression(self):
        cases = {str(i): {'main': measured(103)} for i in range(5)}
        independent = {'0', '1'}
        self.assertFalse(accept.verdict(cases, independent)['performance_target'])
        cases['0']['main'] = measured(104)
        self.assertTrue(accept.verdict(cases, independent)['performance_target'])
        cases['3']['main'] = measured(99)
        result = accept.verdict(cases, independent)
        self.assertEqual(result['regressions'], ['3'])
        self.assertFalse(result['performance_target'])
        cases['3']['main'] = accept.repeatability([99,100,100,99,100,99,99,100]+[100]*8)
        result = accept.verdict(cases, independent)
        self.assertEqual(result['inconclusive'], ['3'])
        self.assertFalse(result['performance_target'])
        with self.assertRaises(ValueError):
            accept.repeatability([100]*8)

    def test_independent_campaigns(self):
        frozen = {s: dict(campaign=s, role='regression', mod_names=['m'], mods_sha256='old')
                  for s in accept.HASHES.values()}
        a, b = 'b'*64, 'c'*64
        frozen[a] = dict(campaign='a', role='holdout', mod_names=[], mods_sha256='a')
        frozen[b] = dict(campaign='b', role='holdout', mod_names=['m'], mods_sha256='b')
        cases = {k: v.copy() for k,v in frozen.items()}
        self.assertEqual(accept.cohort(cases, frozen), {a,b})
        frozen[b]['campaign']='a'
        with self.assertRaises(ValueError):
            accept.cohort(cases, frozen)
        frozen[b]['campaign']='b'
        del cases[a]
        with self.assertRaises(ValueError):
            accept.cohort(cases, frozen)

    def test_frozen_matrix_keeps_slow_regression_arms(self):
        # Exercise the full evaluator, without mixing holdout results with
        # the five public regression fixtures or counting fallback as GPU.
        public = set(accept.HASHES.values())
        all_keys = sorted(public) + ['a'*64, 'b'*64]
        slow = all_keys[0]
        builds = dict(main=dict(files='A'), candidate=dict(files='B'), allow=[])
        cases, frozen = {}, {}
        for key in all_keys:
            role = 'regression' if key in public else 'holdout'
            content = dict(mods_sha256=key, mod_names=[] if key == 'a'*64 else ['mod'])
            frozen[key] = dict(role=role, campaign=key, **content)
            runs = [(key, tag) for tag in 'abbabaab'*2]
            cases[key] = dict(base=(key,'base'), joint=(key,'joint'), main=runs, cpu=runs, **content)

        def fake(path, build, mode, seen):
            key, tag = path
            meta = dict(save_sha256=key, adapter_check=dict(luid='gpu'), upstream_metrics={})
            stats = dict(mods=[(n, '-') for n in cases[key]['mod_names']], mods_sha256=key, workers=['8'])
            return meta, stats, (key,'card'), 100 if tag=='b' else 98 if key==slow else 107

        spec = dict(cases=cases, builds=builds)
        manifest = dict(cases=frozen, builds=builds)
        with (patch.object(accept, 'read', side_effect=fake),
              patch.object(accept.patches, 'pairing'), patch.object(accept, 'joint'),
              patch.object(accept, 'coverage', return_value={'cpu_only':{'gpu':0}})):
            report = accept.evaluate(spec, manifest)
            self.assertAlmostEqual(report['geometric_mean'],1.07)
            self.assertEqual(report['regressions'],[slow])
            self.assertFalse(report['performance_target'])
            self.assertEqual(report['cases'][slow]['cpu']['adopted'],[0]*8)
            with self.assertRaises(ValueError):
                accept.evaluate(spec, manifest | {'builds':{}})
            cases[slow]['main'] = cases[slow]['main'][:-1]
            with self.assertRaises(ValueError):
                accept.evaluate(spec, manifest)

    def test_resident_traffic_ledger(self):
        s = dict(waves=1,packs=2,rows=40,seen=40,values=23,trimmed=2,zero=10,candidates=35,
                 bytes_in=80+7*8,bytes_out=48,patched=7,reused=136,retained=177,
                 cached=1,sent_states=2,skipped_jobs=1,device_peak=4096)
        self.assertTrue(census_stats.settled(s,29))
        for k in ('bytes_in','bytes_out','patched','reused','retained','cached','sent_states'):
            self.assertFalse(census_stats.settled(s | {k:s[k]+1},29))
        self.assertFalse(census_stats.settled(s | {'device_peak':0},31))
        compressed = s | dict(saved_in=3, saved_out=2, bytes_in=112, bytes_out=32)
        self.assertTrue(census_stats.settled(compressed, 29))
        for bad in (dict(saved_in=4, bytes_in=104), dict(saved_out=3), dict(bytes_out=16)):
            self.assertFalse(census_stats.settled(compressed | bad, 29))

    def test_directory_is_limited_to_live_states(self):
        sample = dict(waves=2,packs=2,rows=23,seen=23,values=5,trimmed=3,zero=4,candidates=12,
                      bytes_in=12*(2+7)+8*(3*23+5),bytes_out=8*(4*23+5),sent_states=7)
        self.assertTrue(census_stats.settled(sample, 31))
        self.assertFalse(census_stats.settled(sample | {'sent_states': 8}, 31))
        self.assertFalse(census_stats.settled(sample | {'sent_states': 0}, 31))

    def test_shadow_totals_and_native_return(self):
        s = dict(captured=10, validated=10, captured_terms=300, kept_terms=42, added_terms=258,
                 captured_rows=60, changed_rows=61, same_rows=9, row_pairs=51, reordered=50,
                 resized=39, reweighted=30, rebuilt_terms=250, state_rows=50, state_count=9)
        self.assertTrue(phase_stats.settled(s))
        w=s | dict(w_copied=99,captured_items=99,w_direct=59,w_fallback=1,w_table_hits=40,w_table_misses=20)
        self.assertTrue(phase_stats.settled(w))
        for key in ('w_copied','w_direct','w_table_hits'):
            self.assertFalse(phase_stats.settled(w | {key:w[key]+1}))
        for changed in (dict(validated=9), dict(kept_terms=43), dict(resized=52),
                        dict(reweighted=52), dict(rebuilt_terms=301), dict(state_rows=61)):
            self.assertFalse(phase_stats.settled(s | changed))

    def test_rotated_dx11_selection(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            logs = folder/'logs'
            logs.mkdir()
            (folder/'vram.csv').write_text('seconds,luid,node,running_3d\n1,id,0,5\n2,id,0,11\n')
            line = '[gfx_dx11_master_context.cpp:149]: Selected adapter: {} (3981.75 MB)\n'
            (logs/'debug.log').write_text('')
            (logs/'debug.4.log').write_text(line.format('Example'))
            self.assertEqual(vram.render_luid(folder, 0, 3, {'id':'Example'}), 'id')
            (logs/'debug.log').write_text(line.format('Different'))
            with self.assertRaises(ValueError):
                vram.render_luid(folder, 0, 3, {'id':'Example'})

    def test_weight_receipts(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            (folder/'clock_ms.txt').write_text('0')
            (folder/'ticks.csv').write_text('1,Processing Tick: 1901.1.1.0\n5,Processing Tick: 1901.1.2.0\n')
            meta = dict(profile='tuned', custom_save=True, pid=17, upstream_device=0,
                        start='1901-01-01', end='1901-01-02')
            def line(i, **data):
                row = dict(ms=1000*i,pid=17,mode=47,mask=1,ordinal=0,active=1,fail=0,
                           groups=i,levels=5*i,queries=5*i,attempts=10*i,edges=34*i,visited=3*i,
                           present=i,checked=10*i,applied=0,fallback=0,ns=5000*i)
                row.update(data)
                return ' '.join(f'{k}={v}' for k,v in row.items())
            path = folder/'engine.csv.upstream'
            path.write_text(line(1)+'\n'+line(4))
            result=phase_stats.weight_evidence(folder,meta,47)
            self.assertEqual((result['checked'],result['queries'],result['edges']),(30,15,102))
            for bad in (dict(fail=-32),dict(checked=38),dict(applied=1),dict(visited=999),
                        dict(queries=22),dict(active=0),dict(mode=48)):
                path.write_text(line(1)+'\n'+line(4,**bad))
                with self.assertRaises(ValueError):
                    phase_stats.weight_evidence(folder,meta,47)

    def test_extended_phase_receipt_is_atomic(self):
        values=dict.fromkeys(phase_stats.HEADER+phase_stats.FIELDS+phase_stats.PEAK+phase_stats.INCREMENTAL,0)
        values.update(mode=44,mask=5,pid=10,active=1,luid=17)
        def parse():
            return phase_stats.parse(' '.join(f'{k}={v}' for k,v in values.items()),
                                     {'upstream_device':0,'pid':10},44)
        self.assertEqual(parse()['missed_writes'],0)
        del values['marked']
        with self.assertRaises(ValueError):
            parse()
