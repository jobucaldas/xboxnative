# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for check-steam-provider-exports.py. All PE files are synthetic and built in memory."""
import contextlib
import importlib.util
import io
import json
import os
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('provider_exports', TOOLS / 'check-steam-provider-exports.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

SECTION_RVA, SECTION_RAW = 0x1000, 0x400


class Section:
    def __init__(self):
        self.b = bytearray()

    def here(self):
        return SECTION_RVA + len(self.b)

    def put(self, data, align=4):
        while len(self.b) % align:
            self.b.append(0)
        rva = self.here()
        self.b += data
        return rva

    def cstr(self, text):
        return self.put(text.encode() + b'\0', 1)


def export_directory(sec, dll, entries):
    """entries: [(name or None, forwarder or None)], ordinals start at 1. Forwarder strings live inside the directory."""
    start = sec.put(bytes(40))
    funcs = [0] * len(entries)
    for i, (name, fwd) in enumerate(entries):
        funcs[i] = sec.cstr(fwd) if fwd else 0x3000 + i   # 0x3000+ is fake code outside the directory
    named = [(n, i) for i, (n, _) in enumerate(entries) if n]
    name_rvas = [sec.cstr(n) for n, _ in named]
    aof = sec.put(struct.pack(f'<{len(funcs)}I', *funcs))
    aon = sec.put(struct.pack(f'<{len(named)}I', *name_rvas))
    aono = sec.put(struct.pack(f'<{len(named)}H', *[i for _, i in named]), 2)
    dll_rva = sec.cstr(dll)
    end = sec.here()
    struct.pack_into('<IIHHIIIIIII', sec.b, start - SECTION_RVA, 0, 0, 0, 0, dll_rva, 1, len(funcs), len(named), aof, aon, aono)
    return start, end - start


def build_pe(bits=64, exports=None, imports=None, delay=None, dll='steam_api64.dll'):
    """A minimal PE with one section. imports/delay: {dll: [symbol name or int ordinal]}."""
    sec, dirs = Section(), {}
    flag, fmt = (1 << 63, 'Q') if bits == 64 else (1 << 31, 'I')

    def thunks(symbols):
        items = [flag | s if isinstance(s, int) else sec.put(struct.pack('<H', 0) + s.encode() + b'\0', 2) for s in symbols]
        return sec.put(struct.pack(f'<{len(items) + 1}{fmt}', *items, 0), 8)

    if exports is not None:
        dirs[0] = export_directory(sec, dll, exports)
    if imports:
        descs = [struct.pack('<IIIII', thunks(syms), 0, 0, sec.cstr(name), 0) for name, syms in imports.items()]
        dirs[1] = (sec.put(b''.join(descs) + bytes(20)), 20 * (len(descs) + 1))
    if delay:
        descs = [struct.pack('<IIIIIIII', 1, sec.cstr(name), 0, 0, thunks(syms), 0, 0, 0) for name, syms in delay.items()]
        dirs[13] = (sec.put(b''.join(descs) + bytes(32)), 32 * (len(descs) + 1))
    dd = 112 if bits == 64 else 96
    optsize = dd + 16 * 8
    opt = bytearray(optsize)
    struct.pack_into('<H', opt, 0, 0x20b if bits == 64 else 0x10b)
    struct.pack_into('<I', opt, 60, SECTION_RAW)
    struct.pack_into('<I', opt, dd - 4, 16)
    for index, (rva, size) in dirs.items():
        struct.pack_into('<II', opt, dd + 8 * index, rva, size)
    pe = 0x80
    head = bytearray(SECTION_RAW)
    head[:2] = b'MZ'
    struct.pack_into('<I', head, 0x3c, pe)
    head[pe:pe + 4] = b'PE\0\0'
    struct.pack_into('<HHIIIHH', head, pe + 4, 0x8664 if bits == 64 else 0x14c, 1, 0, 0, 0, optsize, 0x2022)
    head[pe + 24:pe + 24 + optsize] = opt
    raw = (len(sec.b) + 0x1ff) & ~0x1ff
    struct.pack_into('<8sIIII', head, pe + 24 + optsize, b'.rdata', len(sec.b), SECTION_RVA, raw, SECTION_RAW)
    return bytes(head) + bytes(sec.b) + bytes(raw - len(sec.b))


def provider(extra=(), skip=(), bits=64):
    names = [n for n in tool.CORE + tool.SIGNALING if n not in skip] + list(extra)
    return build_pe(bits, exports=[(n, None) for n in names])


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = tool.main(list(argv))
    return rc, out.getvalue(), err.getvalue()


class TestCase(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.dir = Path(scratch.name)

    def write(self, name, data):
        path = self.dir / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return str(path)


class ExportParsing(TestCase):
    def test_named_exports_for_pe32_and_pe32plus(self):
        for bits in (32, 64):
            exports = tool.PE(build_pe(bits, exports=[('Alpha', None), (None, None), ('Beta', None)])).exports()
            self.assertEqual(exports['names'], {'Alpha': None, 'Beta': None}, bits)
            self.assertEqual(exports['ordinals'], {1, 2, 3}, bits)

    def test_forwarded_exports_are_reported_with_their_target(self):
        for bits in (32, 64):
            exports = tool.PE(build_pe(bits, exports=[('Real', None), ('Fwd', 'other.Target')])).exports()
            self.assertEqual(exports['names'], {'Real': None, 'Fwd': 'other.Target'}, bits)

    def test_no_export_directory_is_empty(self):
        self.assertEqual(tool.PE(build_pe(64)).exports(), {'names': {}, 'ordinals': set()})

    def test_rejects_invalid_and_truncated_images(self):
        good = build_pe(64, exports=[('Alpha', None)])
        bad_sig = bytearray(good)
        bad_sig[0x80:0x84] = b'XX\0\0'
        bad_magic = bytearray(good)
        struct.pack_into('<H', bad_magic, 0x80 + 24, 0x107)
        for label, data in (('empty', b''), ('text', b'not a pe at all' * 8), ('pe sig', bytes(bad_sig)),
                            ('magic', bytes(bad_magic)), ('headers', good[:0x90]), ('sections', good[:0x80 + 24 + 100]),
                            ('export data', good[:SECTION_RAW + 20]), ('name table', good[:SECTION_RAW + 54])):
            with self.assertRaises(tool.PEError, msg=label):
                tool.PE(data).exports()


class ImportParsing(TestCase):
    def test_direct_and_delay_imports_for_both_widths(self):
        for bits in (32, 64):
            pe = tool.PE(build_pe(bits, imports={'KERNEL32.dll': ['Sleep'], 'STEAM_API64.DLL': ['SteamAPI_Init', 7]},
                                  delay={'steam_api.dll': ['SteamAPI_Shutdown']}))
            self.assertEqual(set(pe.imports()), {('kernel32.dll', 'Sleep'), ('steam_api.dll', 'SteamAPI_Shutdown'),
                             ('steam_api64.dll', 7), ('steam_api64.dll', 'SteamAPI_Init')}, bits)

    def test_truncated_import_table_is_rejected(self):
        data = build_pe(64, imports={'steam_api64.dll': ['SteamAPI_Init']})
        with self.assertRaises(tool.PEError):
            tool.PE(data[:SECTION_RAW + 24]).imports()


class ProfileAudit(TestCase):
    def test_all_present_passes_strict(self):
        path = self.write('steam_api64.dll', provider())
        rc, out, _ = run(path, '--strict', '--json')
        report = json.loads(out)
        self.assertEqual((rc, report['missing_core'], report['missing_signaling'], report['ok']), (0, [], [], True))
        self.assertEqual(len(report['present']), len(tool.CORE) + len(tool.SIGNALING))
        self.assertIn('nothing was executed', report['claim'])

    def test_missing_signaling_is_reported_and_only_strict_fails(self):
        gone = 'SteamAPI_ISteamNetworkingSockets_ConnectP2PCustomSignaling'
        path = self.write('steam_api.dll', provider(skip=(gone,), bits=32))
        rc, out, _ = run(path, '--json')
        report = json.loads(out)
        self.assertEqual((rc, report['missing_signaling'], report['missing_core']), (0, [gone], []))
        self.assertNotIn(gone, report['present'])
        rc, out, _ = run(path, '--strict')
        self.assertEqual(rc, 1)
        self.assertIn('missing_signaling (1):\n  ' + gone, out)

    def test_missing_core_fails_strict_and_core_profile_ignores_signaling(self):
        path = self.write('p.dll', provider(skip=('SteamAPI_RunCallbacks',)))
        rc, out, _ = run(path, '--strict', '--json')
        self.assertEqual((rc, json.loads(out)['missing_core']), (1, ['SteamAPI_RunCallbacks']))
        path = self.write('q.dll', build_pe(64, exports=[(n, None) for n in tool.CORE]))
        self.assertEqual(run(path, '--strict', '--profile', 'core')[0], 0)
        self.assertEqual(run(path, '--strict')[0], 1)

    def test_forwarded_required_export_counts_as_present_and_is_listed(self):
        entries = [(n, None) for n in tool.CORE[1:] + tool.SIGNALING] + [(tool.CORE[0], 'steamclient64.SteamAPI_Init')]
        path = self.write('p.dll', build_pe(64, exports=entries))
        rc, out, _ = run(path, '--strict')
        self.assertEqual(rc, 0)
        self.assertIn('SteamAPI_Init -> steamclient64.SteamAPI_Init', out)

    def test_unreadable_provider_exits_2(self):
        self.assertEqual(run(self.write('bad.dll', b'MZ' + bytes(100)))[0], 2)
        self.assertEqual(run(str(self.dir / 'absent.dll'))[0], 2)


class GameDiff(TestCase):
    def test_all_imports_matched_exits_0(self):
        prov = self.write('steam_api64.dll', provider())
        game = self.write('Game.exe', build_pe(64, imports={'KERNEL32.dll': ['Sleep'],
                          'steam_api64.dll': ['SteamAPI_Init', 'SteamAPI_RunCallbacks']},
                          delay={'steam_api64.dll': ['SteamAPI_Shutdown']}))
        rc, out, _ = run(prov, '--game-pe', game, '--json')
        game_report = json.loads(out)['game']
        self.assertEqual(rc, 0)
        self.assertEqual(game_report['matched'], ['SteamAPI_Init', 'SteamAPI_RunCallbacks', 'SteamAPI_Shutdown'])
        self.assertEqual(game_report['missing_from_provider'], [])

    def test_missing_symbol_is_named_and_fails_without_strict(self):
        prov = self.write('steam_api64.dll', provider())
        game = self.write('Game.exe', build_pe(64, imports={'steam_api64.dll': ['SteamAPI_Init', 'SteamAPI_NotThere']}))
        rc, out, _ = run(prov, '--game-pe', game, '--json')
        game_report = json.loads(out)['game']
        self.assertEqual(rc, 1)
        self.assertEqual(game_report['missing_from_provider'], ['SteamAPI_NotThere'])
        self.assertEqual(game_report['matched'], ['SteamAPI_Init'])
        self.assertIn('missing_from_provider (1):\n  SteamAPI_NotThere', run(prov, '--game-pe', game)[1])

    def test_ordinal_imports_are_checked_against_exported_ordinals(self):
        prov = self.write('steam_api64.dll', build_pe(64, exports=[('SteamAPI_Init', None), ('SteamAPI_Shutdown', None)]))
        game = self.write('Game.exe', build_pe(64, imports={'steam_api64.dll': [2, 9]}))
        rc, out, _ = run(prov, '--game-pe', game, '--json')
        game_report = json.loads(out)['game']
        self.assertEqual((rc, game_report['matched'], game_report['missing_from_provider']), (1, ['#2'], ['#9']))

    def test_game_dir_scans_exe_and_dll_skips_bad_files_and_the_provider(self):
        prov = self.write('steam_api64.dll', provider())
        self.write('game/Game.exe', build_pe(64, imports={'steam_api64.dll': ['SteamAPI_Init']}))
        self.write('game/Data/Plugin.dll', build_pe(64, imports={'steam_api64.dll': ['SteamAPI_Gone']}))
        self.write('game/Data/Managed.dll', b'not native')
        self.write('game/Data/readme.txt', b'x')
        self.write('game/steam_api64.dll', provider())
        rc, out, _ = run(prov, '--game-dir', str(self.dir / 'game'), '--json')
        game_report = json.loads(out)['game']
        self.assertEqual(rc, 1)
        self.assertEqual(game_report['scanned'], 3)
        self.assertEqual(game_report['missing_from_provider'], ['SteamAPI_Gone'])
        self.assertEqual(len(game_report['importing_steam_api']), 2)
        self.assertEqual(len(game_report['skipped']), 1)
        self.assertIn('Managed.dll', game_report['skipped'][0])

    def test_bad_explicit_game_pe_or_missing_dir_exits_2(self):
        prov = self.write('steam_api64.dll', provider())
        self.assertEqual(run(prov, '--game-pe', self.write('Game.exe', b'MZ junk'))[0], 2)
        self.assertEqual(run(prov, '--game-dir', str(self.dir / 'nope'))[0], 2)

    def test_game_without_steam_imports_notes_the_blind_spot_and_bitness_mismatch_warns(self):
        prov = self.write('steam_api64.dll', provider())
        rc, out, _ = run(prov, '--game-pe', self.write('Unity.exe', build_pe(64, imports={'KERNEL32.dll': ['Sleep']})))
        self.assertEqual(rc, 0)
        self.assertIn('managed P/Invoke', out)
        game = self.write('Old.exe', build_pe(32, imports={'steam_api.dll': ['SteamAPI_Init']}))
        rc, out, _ = run(prov, '--game-pe', game, '--json')
        self.assertEqual((rc, len(json.loads(out)['game']['warnings'])), (0, 1))


class CrossCheck(TestCase):
    LLVM = 'File: x\nExport {\n  Ordinal: 1\n  Name: Alpha\n  RVA: 0x10\n}\nExport {\n  Ordinal: 2\n  Name: Beta\n  ForwardedTo: o.B\n}\n'

    def test_parse_llvm_output(self):
        self.assertEqual(tool.parse_llvm_exports(self.LLVM), {'Alpha', 'Beta'})

    def cross(self, names, which, stdout=LLVM):
        proc = subprocess.CompletedProcess([], 0, stdout, '')
        with mock.patch.object(tool.shutil, 'which', return_value=which), mock.patch.object(tool.subprocess, 'run', return_value=proc):
            return tool.cross_check('x.dll', names)

    def test_agree_disagree_and_unavailable(self):
        self.assertEqual(self.cross(['Alpha', 'Beta'], '/bin/llvm-readobj'),
                         {'available': True, 'agree': True, 'only_python': [], 'only_llvm': []})
        result = self.cross(['Alpha', 'Gamma'], '/bin/llvm-readobj')
        self.assertEqual((result['agree'], result['only_python'], result['only_llvm']), (False, ['Gamma'], ['Beta']))
        self.assertEqual(self.cross(['Alpha'], None), {'available': False})

    def test_disagreement_fails_the_run(self):
        path = self.write('p.dll', provider())
        with mock.patch.object(tool, 'cross_check', return_value={'available': True, 'agree': False, 'only_python': ['a'], 'only_llvm': []}):
            self.assertEqual(run(path, '--cross-check')[0], 1)
        with mock.patch.object(tool, 'cross_check', return_value={'available': False}):
            self.assertEqual(run(path, '--cross-check')[0], 0)


class FetchHook(unittest.TestCase):
    def test_fetch_script_parses_and_audits_both_providers_without_failing_the_fetch(self):
        script = TOOLS / 'fetch-gbe-fork.sh'
        subprocess.run(['bash', '-n', str(script)], check=True)
        text = script.read_text()
        for dll in ('steam_api64.dll', 'steam_api.dll'):
            self.assertIn(f'check-steam-provider-exports.py" "$out/{dll}"', text)
        self.assertIn('|| echo', text.split('check-steam-provider-exports.py')[1].splitlines()[0])


if __name__ == '__main__':
    unittest.main()
