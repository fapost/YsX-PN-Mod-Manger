"""Offline fixtures for P3.3. No live capture or game process required."""
from pathlib import Path
import sys
import unittest
from tempfile import TemporaryDirectory
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
from combat_report import report, summarize

HEADER='[WC_FLASH] [P3] epoch=1 tick=2 cast=1 arm=1 owner=1 hero=1 time=0.01 event='
ARM=HEADER+'arm'


def contact(manual=0, guard=0, parry=0, age=0, live=5, shadow=None):
    return HEADER+f'contact manual={manual} guard={guard} parry={parry} age={age} window=0.2 live={live} shadow={live if shadow is None else shadow}'


class ReportTest(unittest.TestCase):
    def test_empty(self):
        for lines in [[],['unrelated'],[ARM],[HEADER+'zero_delta']]:
            r=report(lines)
            self.assertEqual(r['status'],'no_contacts')
            self.assertEqual(len(r['missing_inputs']),5)

    def test_inputs(self):
        rows=[contact(1,age=.2,live=2),contact(1,age=.1,live=3),contact(guard=1,live=4),
              contact(guard=1,parry=1,live=4),contact()]
        for i,line in enumerate(rows,2):
            r=report([ARM,line])
            self.assertEqual(r['status'],'captured')
            self.assertEqual(r['candidate_lines'][f'C0{i}'],[2])
            self.assertEqual(len(r['missing_inputs']),4)

    def test_boundary(self):
        self.assertEqual(report([ARM,contact(1,age=.199999)])['contacts'][0]['mode'],'outside')

    def test_missing_and_stale(self):
        for marker in ['[WC_FLASH] [READY]',HEADER+'end_marker',HEADER+'reset',HEADER+'warning']:
            r=report([ARM,marker,contact()])
            self.assertEqual(r['status'],'review')
            self.assertEqual(r['events']['no_arm_in_log'],1)
            self.assertEqual(r['candidate_lines']['C06'],[])

    def test_reentry(self):
        r=report([ARM,contact(),contact(live=2),contact().replace('hero=1','hero=2')])
        self.assertEqual(r['candidate_lines']['C07'],[3])
        self.assertEqual(r['repeated_contacts'][0]['first'],2)

    def test_reward_trace(self):
        seq=[ARM,contact(1,age=.1,live=3),'[WC_FLASH] [PERFECT]',HEADER+'zero_delta',
             HEADER+'positive_delta',(HEADER+'actor').replace('hero=1','hero=2'),
             HEADER+'actor','[WC_FLASH] [END]',HEADER+'reset']
        r=report(seq)
        self.assertEqual(r['candidate_lines']['C08'],[4,5])
        self.assertEqual(r['candidate_lines']['C09'],[6,7])
        self.assertFalse(r['candidate_lines']['C10'])
        self.assertEqual(r['reward_windows'][0]['stop'],'end')
        self.assertEqual(r['status'],'captured')
        reset=report(seq[:4]+[HEADER+'reset',HEADER+'positive_delta'])
        self.assertEqual(reset['candidate_lines']['C10'],[5])
        self.assertFalse(reset['candidate_lines']['C08'])
        for suffix in ([],['[WC_FLASH] [READY]'],[HEADER.replace('epoch=1','epoch=2')+'actor']):
            self.assertEqual(report(seq[:4]+suffix)['status'],'review')
        self.assertEqual(report(['[WC_FLASH] [END]'])['status'],'review')
        self.assertEqual(report([contact(live=3),'[WC_FLASH] [PERFECT]'])['reward_windows'],[])

    def test_invalid(self):
        for line in [HEADER+'observer_error',HEADER+'unexpected',contact()+' hero=1',contact(age='nan'),
                     contact(live=-1),contact(manual=2),contact(parry=1),contact().replace('tick=2','tick=1'),
                     contact().replace('time=0.01','time=0'),contact().replace('age=0 ','')]:
            r=report([ARM,line])
            self.assertEqual(r['invalid'],[2])
            self.assertFalse(r['contacts'])

    def test_difference(self):
        r=report([ARM,contact(shadow=4)])
        self.assertEqual(r['status'],'review')
        self.assertEqual(r['differences'][0]['line'],2)

    def test_legacy(self):
        r=report([ARM,HEADER+'contact live=3 shadow=3'])
        self.assertEqual(r['status'],'captured')
        self.assertEqual(len(r['missing_inputs']),5)

    def test_files(self):
        with TemporaryDirectory() as d:
            a,b,c=[Path(d)/n for n in ('a','b','c')]
            a.write_text(ARM+'\n'+contact(),encoding='utf-8-sig')
            b.write_text(contact(),encoding='utf8')
            c.write_text(ARM,encoding='utf8')
            r=summarize([a,b,c])
            self.assertEqual(r['status'],'review')
            self.assertEqual(r['no_contacts'],[str(c)])
            self.assertEqual(r['files'][1]['events']['no_arm_in_log'],1)
            self.assertEqual(r['missing_inputs'],['C02','C03','C04','C05'])
            self.assertEqual(summarize([a])['status'],'captured')


if __name__=='__main__':
    unittest.main()
