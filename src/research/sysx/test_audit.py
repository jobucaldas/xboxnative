"""The committed sysx CSVs and MLP route tables must match their generators."""
import csv
import importlib.util
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location('sysx_audit', HERE / 'audit.py')
audit = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(audit)
SOURCE = audit.ROOT / 'research/wine-coverage/megabonk-imports-vs-wine.csv'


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
                         [r for r in self.rows if r['status'] in audit.TODO_STATUSES])

    def test_wine_pe_donor_is_not_reported_missing(self):
        donor = [r for r in self.rows if r['tree_route'] == 'wine-pe']
        self.assertTrue(donor)
        self.assertEqual({r['status'] for r in donor}, {'donor-unverified'})

    def test_committed_csvs_use_lf_line_endings(self):
        for name in ('sysx-route-audit.csv', 'sysx-todo.csv'):
            self.assertNotIn(b'\r', (audit.ROOT / 'research' / name).read_bytes())

    def test_uwph_mlp_routes_match_generator(self):
        with tempfile.TemporaryDirectory() as tmp:
            sandbox = pathlib.Path(tmp)
            for rel in (
                'src/tools/xbox/import_map.json',
                'src/xbox-test/uwph/host/gen-mlp-map.py',
            ):
                dest = sandbox / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(audit.ROOT / rel, dest)
            subprocess.run(
                [sys.executable, '-I', str(sandbox / 'src/xbox-test/uwph/host/gen-mlp-map.py')],
                check=True,
            )
            for rel in (
                'src/xbox-test/uwph/host/mlp_routes.h',
                'src/xbox-test/uwph/host/mlp_overrides.h',
            ):
                self.assertEqual(
                    (audit.ROOT / rel).read_text(),
                    (sandbox / rel).read_text(),
                    f'{rel} drifted from gen-mlp-map.py output',
                )


if __name__ == '__main__':
    unittest.main()
