import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'scripts'))
from trade_cpu_diagnostics import DeltaAudit


def checkpoint(choice=b'abcdefghijkl',value=b'2'):
    body=b'SAV01000123456700000abc\n\tgame_date=1904.7.1\n\treal_date=126.12.30\n}\nlocal_date_time={\n\tpacked_date_time=123\n}'
    return (body.ljust(4096,b' ') + b'\nnaval_battle_manager={\n\tdatabase={\n'
            b'\t\t\tend_ships_breakdown="\x16ships!\x15v; 1\x15!\x15tooltippable_concept '
            b'\x15tooltip:dw_1813705710,'+choice[:11]+b'=,DATA_GAME_CONCEPT_TYPE_NAME_TOOLTIP,GameConceptTypeTooltip "'
            b'\n}\nnaval_mission_manager={\ncount='+value+b'\n}')


class ComparisonEvidence(unittest.TestCase):
    def test_controls_define_differences_without_rewriting_digest(self):
        a=checkpoint()
        audit=DeltaAudit(a,checkpoint(b'Z1234567890'),'1904.7.1')
        x=audit.inspect(a)
        y=audit.inspect(checkpoint(b'Q1234567890'))
        self.assertEqual(y['changed'],1)
        self.assertTrue(y['outside_equal'])
        self.assertNotEqual(x['digest'],y['digest'])
        self.assertFalse(audit.inspect(checkpoint(value=b'9'))['outside_equal'])
        self.assertFalse(audit.inspect(checkpoint(b'!1234567890'))['outside_equal'])

    def test_new_variation_is_not_ignored(self):
        a=checkpoint()
        audit=DeltaAudit(a,a,'1904.7.1')
        self.assertFalse(audit.inspect(checkpoint(b'c0123456789'))['outside_equal'])
        with self.assertRaises(ValueError):
            DeltaAudit(a,checkpoint(value=b'8'),'1904.7.1')
