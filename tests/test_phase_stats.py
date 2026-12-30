from pathlib import Path
import tempfile
import unittest
import phase_stats as stats
import resident_compare as compare
import upstream_stats as up


class PhaseTests(unittest.TestCase):
    def test_arms(self):
        rows = [(k,90 if k=='F' else 100,{}) for k in compare.PHASE_ORDER]
        for key in ('SF','AF','BF','HF'):
            self.assertTrue(compare.pair(rows,*key)['screen'])
        up.check_options('phase-check','region-check-cpu',None)
        up.check_options('phase-gpu','region-cpu',None)
        with self.assertRaises(ValueError):
            up.check_options('phase-check','region-cpu',None)
        with self.assertRaises(ValueError):
            up.validate('phase-gpu',5,True,0,True)
        self.assertIn('phase-check',up.DIAGNOSTICS)

    def test_join_and_publication(self):
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        folder=Path(temp.name)
        (folder/'clock_ms.txt').write_text('1000')
        (folder/'ticks.csv').write_text('1,Processing Tick: 1836.8.1.0\n3,Processing Tick: 1836.8.2.0\n')
        meta=dict(profile='tuned',custom_save=True,upstream='phase-gpu',upstream_device=0,
                  upstream_mask=5,pid=41,start='1836-08-01',end='1836-08-02',ai_schedule='region-cpu')
        def point(i,**override):
            x=dict.fromkeys(stats.HEADER+stats.FIELDS+stats.PEAK,0)
            x.update(ms=i*1000,pid=41,mode=46,mask=5,ordinal=0,luid=45,active=1,
                     launch=i,run_ns=i,jobs=60*i,repeat=10*i,tables=2,peak_seq=5,
                     state_join=i,market_join=i,stats_join=i,country_join=i,
                     state_count=10*i,state_rows=20*i,terms=80*i,market_count=i,
                     links=10*i,pop=20*i,stats=10*i,country=10*i,ai=i,weighted=10*i,
                     max_batch=10,publish_ns=40*i)
            for a,b in stats.PUBLISH.items():
                x[a]=x[b]
            x.update(override)
            return ' '.join(f'{k}={v}' for k,v in x.items())
        f=folder/'engine.csv.upstream'
        f.write_text(point(2)+'\n'+point(3,state_applied=29)+'\n'+point(4))
        result=up.evidence(folder,meta)
        self.assertEqual((result['samples'],result['state_applied'],result['session_tables']),(2,20,2))
        for bad in ('early','missing_join','stale','timeouts','mismatch','fail'):
            f.write_text(point(2)+'\n'+point(4,**{bad:1}))
            with self.assertRaises(ValueError):
                up.evidence(folder,meta)
        for bad in (dict(state_join=2),dict(stats_join=2),dict(ai_applied=3),dict(luid=42),
                    dict(pop=40,stats_applied=40),dict(links=20)):
            f.write_text(point(2)+'\n'+point(4,**bad))
            with self.assertRaises(ValueError):
                up.evidence(folder,meta)
