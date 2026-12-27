import json
from pathlib import Path
import tempfile
import unittest

from tests.test_compare_custom import make_run
import compare_patches
import compare_three
from v3 import digest


class ThreeWayTests(unittest.TestCase):
    def setUp(self):
        root=Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.paths=[root/name for name in ('vanilla','main','test')]
        manifests=[]
        for folder, code in zip(self.paths, ('','a','b')):
            meta=make_run(folder,bool(code))
            for name in ('content_load.json','input_content.json'):
                (folder/name).write_text('{"enabledMods":[]}')
            meta['content_sha256']=digest(folder/'input_content.json')
            debug=folder/'logs/debug.log'
            debug.write_text(debug.read_text().replace('Example mod|1.0\n',''))
            if code:
                meta['files_verified'][compare_patches.QUEUE]=meta['queue_sha256']=code*64
                manifests.append(dict(commit=code*40,files=meta['files_verified']))
            else:
                meta['files_verified']={}
            (folder/'run.json').write_text(json.dumps(meta))
        self.manifest=compare_patches.pairing(*manifests,[compare_patches.QUEUE])

    def test_three_way(self):
        result=compare_three.series(self.paths,self.manifest)
        self.assertEqual(result['median_paired_ratios'],
                         dict(main_over_vanilla=2,candidate_over_vanilla=2,candidate_over_main=1))
        for paths in (self.paths[:-1],self.paths*2,self.paths[::-1]):
            with self.assertRaises(ValueError):
                compare_three.series(paths,self.manifest)

    def test_changed_state_or_vanilla_install(self):
        save=self.paths[2]/'save games/autosave.v3'
        before=save.read_bytes()
        save.write_bytes(before.replace(b'population=45', b'population=46'))
        with self.assertRaisesRegex(ValueError, 'Different simulation'):
            compare_three.series(self.paths,self.manifest)
        save.write_bytes(before)
        meta=self.paths[0]/'run.json'
        meta.write_text(json.dumps(json.loads(meta.read_text()) | dict(files_verified={'version.dll':'x'})))
        with self.assertRaisesRegex(ValueError,'bare'):
            compare_three.series(self.paths,self.manifest)
