#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for audio import auditing and avrt.dll backend watch."""
import csv
import importlib.util
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
AUDIT_SCRIPT = ROOT / 'src/xbox-test/audio/audit-imports.py'
SAVED_CSV = ROOT / 'research/u32c/megabonk-real-imports.csv'
ROUTES_H = ROOT / 'src/xbox-test/audio/routes.h'
PLAY_RUNTIME_H = ROOT / 'src/xbox-test/app/host/play_runtime.h'

SPEC = importlib.util.spec_from_file_location('audit_imports', AUDIT_SCRIPT)
audit_imports = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(audit_imports)


class ClassifyWinmmSymbolTest(unittest.TestCase):
    def test_categories(self):
        for symbol in ('waveOutOpen', 'waveOutWrite', 'waveOutSetVolume'):
            self.assertEqual(audit_imports.classify_winmm_symbol(symbol), 'waveOut')
        for symbol in ('waveInOpen', 'waveInAddBuffer', 'waveInGetNumDevs'):
            self.assertEqual(audit_imports.classify_winmm_symbol(symbol), 'waveIn')
        for symbol in ('timeGetTime', 'timeBeginPeriod', 'timeSetEvent', 'timeKillEvent'):
            self.assertEqual(audit_imports.classify_winmm_symbol(symbol), 'timer')
        for symbol in ('PlaySoundA', 'PlaySoundW', 'joyGetPosEx', 'UnknownAudioApi', '#42'):
            self.assertEqual(audit_imports.classify_winmm_symbol(symbol), 'other')


class SummarizeAudioImportsTest(unittest.TestCase):
    def test_checked_in_csv_matches_routes(self):
        rows, _ = audit_imports.load_saved_rows(SAVED_CSV)
        summary = audit_imports.summarize_audio_imports(rows)
        self.assertEqual(summary['waveOut'], 10)
        self.assertEqual(summary['waveIn'], 10)
        self.assertEqual(summary['timer'], 3)
        self.assertEqual(summary['other'], 0)
        self.assertEqual(len(summary['by_dll']['winmm.dll']), 23)
        self.assertEqual(len(summary['by_dll']['ole32.dll']), 14)

        routes = audit_imports.parse_route_symbols(ROUTES_H)
        self.assertEqual(set(summary['by_dll']['ole32.dll']), routes['ole32.dll'])
        self.assertTrue(set(summary['by_dll']['winmm.dll']).issubset(routes['winmm.dll']))

    def test_deduplicates_per_image_rows_and_filters_non_audio(self):
        rows = [
            ('game.exe', 'WINMM.DLL', 'waveOutOpen'),
            ('UnityPlayer.dll', 'winmm.dll', 'waveOutOpen'),
            ('UnityPlayer.dll', 'winmm.dll', 'waveInOpen'),
            ('UnityPlayer.dll', 'winmm.dll', 'timeGetTime'),
            ('UnityPlayer.dll', 'winmm.dll', 'PlaySoundW'),
            ('UnityPlayer.dll', 'avrt.dll', 'AvSetMmThreadCharacteristicsW'),
            ('UnityPlayer.dll', 'xaudio2_9.dll', 'XAudio2Create'),
            ('UnityPlayer.dll', 'user32.dll', 'CreateWindowExW'),
        ]
        summary = audit_imports.summarize_audio_imports(rows)
        self.assertEqual(summary['waveOut'], 1)
        self.assertEqual(summary['waveIn'], 1)
        self.assertEqual(summary['timer'], 1)
        self.assertEqual(summary['other'], 1)
        self.assertEqual(summary['by_dll']['avrt.dll'], ['AvSetMmThreadCharacteristicsW'])
        self.assertEqual(summary['by_dll']['xaudio2_9.dll'], ['XAudio2Create'])
        self.assertNotIn('user32.dll', summary['by_dll'])


class AuditImportsCliTest(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run(
            [sys.executable, '-I', str(AUDIT_SCRIPT), *args],
            capture_output=True,
            text=True,
        )

    def write_csv(self, rows, fieldnames=('dll', 'symbol')):
        tmp = tempfile.NamedTemporaryFile('w', suffix='.csv', delete=False, newline='', encoding='utf-8')
        self.addCleanup(Path(tmp.name).unlink, True)
        with tmp:
            writer = csv.writer(tmp)
            writer.writerow(fieldnames)
            writer.writerows(rows)
        return tmp.name

    def test_saved_only_passes_on_checked_in_csv(self):
        proc = self.run_cli('--saved-only')
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn('waveOut=10 waveIn=10 timer=3 other=0 timer/other=3', proc.stdout)
        self.assertIn('capture audited separately from playback', proc.stdout)
        self.assertIn('winmm.dll waveIn capture (10):', proc.stdout)
        self.assertIn('PASS: 37 unique saved audio imports', proc.stdout)

    def load_base_rows(self):
        with SAVED_CSV.open(encoding='utf-8') as stream:
            return [(r['dll'], r['symbol']) for r in csv.DictReader(stream)]

    def test_saved_only_fails_on_unrouted_winmm_symbol(self):
        rows = self.load_base_rows()
        rows.append(('winmm.dll', 'waveInUnroutedFake'))
        bad_csv = self.write_csv(rows)
        proc = self.run_cli('--saved-only', '--csv', bad_csv)
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn('waveInUnroutedFake', proc.stderr)

    def test_saved_only_fails_on_unrouted_ole32_symbol(self):
        rows = self.load_base_rows()
        rows.append(('ole32.dll', 'CoUnroutedFake'))
        bad_csv = self.write_csv(rows)
        proc = self.run_cli('--saved-only', '--csv', bad_csv)
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn('CoUnroutedFake', proc.stderr)

    def test_saved_only_fails_on_missing_audio_dll_or_bad_csv(self):
        no_winmm = self.write_csv([('ole32.dll', 'CoInitializeEx')])
        self.assertNotEqual(self.run_cli('--saved-only', '--csv', no_winmm).returncode, 0)

        bad_cols = self.write_csv([('foo', 'bar')], fieldnames=('a', 'b'))
        self.assertNotEqual(self.run_cli('--saved-only', '--csv', bad_cols).returncode, 0)

        self.assertNotEqual(self.run_cli('--saved-only', '--csv', '/nonexistent/audio.csv').returncode, 0)
        self.assertNotEqual(self.run_cli().returncode, 0)
        self.assertNotEqual(self.run_cli('--saved-only', str(ROOT)).returncode, 0)


class PlayRuntimeAudioWatchTest(unittest.TestCase):
    def test_audio_backend_loaded_watches_avrt_and_dynamic_backends(self):
        text = PLAY_RUNTIME_H.read_text(encoding='utf-8')
        match = re.search(r'static void audioBackendLoaded\(const std::string& key\)\s*\{(.*?)\n\}', text, re.S)
        self.assertIsNotNone(match, 'audioBackendLoaded definition missing')
        body = match.group(1)
        for token in ('"xaudio2_"', '"dsound.dll"', '"winmm.dll"', '"mmdevapi.dll"',
                      '"audioses.dll"', '"avrt.dll"', '"fmod"', '"wwise"', '"ak"'):
            self.assertIn(token, body)
        self.assertGreaterEqual(text.count('audioBackendLoaded(key);'), 3)


if __name__ == '__main__':
    unittest.main()
