"""The committed sysx CSVs must be reproducible from the committed oracle."""
import csv
import importlib.util
import pathlib
import unittest

HERE = pathlib.Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location('sysx_audit', HERE / 'audit.py')
audit = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(audit)
SOURCE = audit.ROOT / 'research/wine-coverage/megabonk-imports-vs-wine.csv'
TODO_STATUSES = {'missing', 'native-export-unverified', 'record-builtin-partial', 'donor-unverified'}


def committed(name):
    with (audit.ROOT / 'research' / name).open(newline='') as stream:
        return list(csv.DictReader(stream))


class SysxAuditTests(unittest.TestCase):
    def setUp(self):
        with SOURCE.open(newline='') as stream:
            self.rows = audit.audit(stream)

    def test_committed_csvs_match_regenerated_inventory(self):
        self.assertEqual(committed('sysx-route-audit.csv'), self.rows)
        self.assertEqual(committed('sysx-todo.csv'),
                         [r for r in self.rows if r['status'] in TODO_STATUSES])

    def test_wine_pe_donor_is_not_reported_missing(self):
        donor = [r for r in self.rows if r['tree_route'] == 'wine-pe']
        self.assertTrue(donor)
        self.assertEqual({r['status'] for r in donor}, {'donor-unverified'})

    def test_committed_csvs_use_lf_line_endings(self):
        for name in ('sysx-route-audit.csv', 'sysx-todo.csv'):
            self.assertNotIn(b'\r', (audit.ROOT / 'research' / name).read_bytes())


if __name__ == '__main__':
    unittest.main()
