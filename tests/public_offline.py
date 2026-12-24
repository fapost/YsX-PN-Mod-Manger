"""Asset-independent release checks. No installed game or SDK cache required."""
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from test_plan import registry_tests
from test_motion import independent, synthetic
from test_words import exercise as exercise_words
from test_offline_assets import metrics
from test_combat_report import ReportTest
from convert_motion import sequence


def main():
    if not __debug__:
        raise RuntimeError('run tests without Python optimization')
    with TemporaryDirectory() as tmp:
        d=Path(tmp)
        registry_tests(d/'registration')
        exercise_words(None,d/'words')
        metrics(d)
        independent()
        bank,target=d/'clip.mdl',d/'rig.mdl'
        bank.write_bytes(synthetic(.5,.3))
        events={'begin':0,'seam':.5,'end':1}
        for leg,arm in ((.35,.4),(.7,.2)):
            target.write_bytes(synthetic(leg,arm))
            result=sequence(bank,target,d/'cache','synthetic','leg',{},events,[0,.5,1])
            a,b=result['clips']
            assert a['events']=={'begin':0} and b['events']=={'seam':0,'end':.5}
            seam=result['seams'][0]
            assert seam['max_translation']==0 and seam['max_degrees']<1e-4
        tests=unittest.defaultTestLoader.loadTestsFromTestCase(ReportTest)
        if not unittest.TextTestRunner(stream=sys.stdout).run(tests).wasSuccessful():
            raise SystemExit(1)
        print('PASS asset-independent release suite')


if __name__=='__main__':
    main()
