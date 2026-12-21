"""Regression checks for retained Switch guest objects. No disc or toolchain required."""
import unittest

from player_dispatch import dispatch_source
from profile_walks import remove_profile_counters


WALK = 'RECOMP_WALK(0x00307BF5u)'
COUNTER = """\tbl\t__aarch64_read_tp\t// aarch64_load_tp_soft
\tadd\tx0, x0, #:tprel_hi12:_spin.3, lsl #12
\tadd\tx0, x0, #:tprel_lo12_nc:_spin.3
\tldr\tw1, [x0]
\tadd\tw1, w1, 1
\tstr\tw1, [x0]
\ttst\tx1, 1023
"""
PAUSE = """\tmov\tw0, 31733
\tmovk\tw0, 0x30, lsl 16
\tstp w19, w20, [x28]
\tstp w21, w22, [x28, 8]
\tstp w23, w24, [x28, 16]
\tstr w25, [x28, 24]
\tbl\trecomp_spin_pause
"""


class TraversalTest(unittest.TestCase):
    def test_preserves_normal_poll_and_both_branch_layouts(self):
        poll = '\tbl\tngb_preserve_poll\n'
        for before, after in [
            ('\tbne\t.L2\n' + PAUSE + '.L2:\n', '\tb\t.L2\n'),
            ('\tbeq\t.L2\n\tb\t.L3\n.L2:\n' + PAUSE, '\tb\t.L3\n'),
        ]:
            result = remove_profile_counters(WALK, poll + COUNTER + before)
            self.assertTrue(result.startswith(poll + after))
            self.assertNotIn('_spin', result)
            self.assertNotIn('__aarch64_read_tp', result)

    def test_rejects_unmatched_or_mixed_profiles(self):
        assembly = COUNTER + '\tbne\t.L2\n' + PAUSE + '.L2:\n'
        for source in ('', WALK * 2, WALK + 'RECOMP_SPIN(0x1234u)', WALK.replace('F5', 'F6')):
            with self.assertRaises(ValueError):
                remove_profile_counters(source, assembly)
        with self.assertRaises(ValueError):
            remove_profile_counters(WALK, assembly.replace('1023', '511'))

    def test_rebuilds_only_uncovered_walks_in_host_and_player(self):
        body = 'void sub_00307B80(void)\n{\n    ' + WALK + ';\n}'
        wait = body.replace('WALK', 'SPIN')
        for player in (True, False):
            self.assertEqual(dispatch_source(body, set(), player=player), body)
            self.assertEqual(dispatch_source(wait, set(), player=player), '')
            self.assertEqual(dispatch_source(body, {'00307B80'}, player=player), '')
            self.assertEqual(dispatch_source(body, set(), rebuild_walks=False, player=player), '')


if __name__ == '__main__':
    unittest.main()
