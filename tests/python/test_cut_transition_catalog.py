#!/usr/bin/env python3
"""Keep the cut picker previews aligned with the native source inventory."""
import json
from pathlib import Path
import sys
import unittest
from xml.etree import ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from generate_cut_transition_previews import NS, paired_groups, transition_number


class CutTransitionCatalogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.groups = list(ET.parse(ROOT / 'data/effects/templates/native_transition_active.xml').getroot())
        cls.pairs = paired_groups(cls.groups)
        cls.names = {a.findtext(NS + 'name'): b.findtext(NS + 'name') for a, b in cls.pairs}

    def test_every_active_catalog_half_has_exactly_one_partner(self):
        inventory = json.loads((ROOT / 'plans/native-transition-inventory.json').read_text())
        records = [r for p in inventory['packages'] for r in p['records'] if r['scope'] == 'transition'
                   and r['status'] in ('Implemented', 'Equivalent', 'Partial')]
        expected_out = {r['source_identifier'].strip('{}').lower() for r in records if r['event_variant'] == 'outgoing'}
        expected_in = {r['source_identifier'].strip('{}').lower() for r in records if r['event_variant'] == 'incoming'}
        actual_out = [a.get('sourceId').strip('{}').lower() for a, _ in self.pairs]
        actual_in = [b.get('sourceId').strip('{}').lower() for _, b in self.pairs]
        self.assertEqual(set(actual_out), expected_out)
        self.assertEqual(set(actual_in), expected_in)
        self.assertEqual(len(actual_out), len(set(actual_out)))
        self.assertEqual(len(actual_in), len(set(actual_in)))

    def test_different_names_and_durations_pair_by_unique_catalog_number(self):
        self.assertEqual(self.names['1.6 Scroll Left (1) 30k'], '1.6 Scroll Left (2) 45k')
        self.assertEqual(self.names['10.10 Smooth Transition Zoom Out A (1) 10k'],
                         '10.10 Smooth Transition Zoom Out B (2) 10k')
        self.assertEqual(self.names['9.13 Smmoth Fast Zoom In (1) 15k'],
                         '9.13 Smooth Fast Zoom In (2) 5k')

    def test_duplicate_catalog_numbers_match_by_name(self):
        self.assertEqual(self.names['8.4 Top Left Corner Spin (1) 15k'], '8.4 Top Left Corner Spin (2) 15k')
        self.assertEqual(self.names['8.4 Top Right Corner Spin (1) 15k'], '8.4 Top Right Corner Spin (2) 15k')

    def test_number_parsing_is_numeric(self):
        self.assertLess(transition_number('2.11 Smooth L to R A (1) 10k'),
                        transition_number('10.1 Zoom Out (1) 10k'))
        self.assertLess(transition_number('10.2 Zoom Out (1) 15k'),
                        transition_number('10.10 Smooth Transition Zoom Out A (1) 10k'))


if __name__ == '__main__':
    unittest.main()
