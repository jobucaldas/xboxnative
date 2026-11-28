#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Diff a Steam API provider DLL's export table against what a game needs (issue #180).

    check-steam-provider-exports.py steam_api64.dll [--profile core|megabonk] [--strict] [--json]
    check-steam-provider-exports.py steam_api64.dll --game-pe Game.exe [--game-dir DIR ...]

Two audits over one provider (steam_api64.dll or steam_api.dll, PE32+ or PE32):
  * profile: the core Steam API exports, plus for `megabonk` the SteamNetworkingSockets custom-signaling
    flat-C-API exports. Reported as present / missing_core / missing_signaling. Only --strict fails on them.
  * game: every symbol a game PE imports (direct and delay) from steam_api64.dll or steam_api.dll, diffed
    against the provider's exports. Any missing_from_provider symbol is a non-zero exit.

This is a static export/import table diff only. Nothing is executed or loaded, so it never says a game runs.
It cannot see managed P/Invoke (Steamworks.NET) or GetProcAddress lookups, only native import tables.
Pure Python, no third-party modules. --cross-check also compares the export names with llvm-readobj if found.
Exit codes: 0 ok, 1 audit failed, 2 unreadable input.
"""
import argparse
import json
import mmap
import os
import re
import shutil
import struct
import subprocess
import sys

CORE = (
    'SteamAPI_Init', 'SteamAPI_InitFlat', 'SteamAPI_Shutdown', 'SteamAPI_RunCallbacks',
    'SteamAPI_RestartAppIfNecessary', 'SteamAPI_RegisterCallback', 'SteamAPI_UnregisterCallback',
    'SteamAPI_RegisterCallResult', 'SteamAPI_UnregisterCallResult', 'SteamInternal_CreateInterface',
    'SteamInternal_ContextInit', 'SteamInternal_FindOrCreateUserInterface',
    'SteamInternal_FindOrCreateGameServerInterface',
)
SIGNALING = (
    'SteamAPI_ISteamNetworkingSockets_ConnectP2PCustomSignaling',
    'SteamAPI_ISteamNetworkingSockets_ReceivedP2PCustomSignal',
    'SteamAPI_ISteamNetworkingSockets_InitAuthentication',
    'SteamAPI_ISteamNetworkingSockets_GetAuthenticationStatus',
    'SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess',
    'SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus',
)
PROFILES = {'core': (CORE, ()), 'megabonk': (CORE, SIGNALING)}
STEAM_DLL = re.compile(r'^steam_api(64)?\.dll$', re.I)
CLAIM = 'static export/import table diff only; nothing was executed or loaded'

MAX_SECTIONS = 96
MAX_EXPORTS = 1 << 16
MAX_DESCRIPTORS = 4096
MAX_THUNKS = 1 << 16


class PEError(ValueError):
    pass


def _u(fmt, data, off):
    try:
        return struct.unpack_from(fmt, data, off)
    except struct.error:
        raise PEError(f'truncated at file offset 0x{off:x}') from None


class PE:
    """Bounds-checked reader for the export, import and delay-import tables of a PE32 or PE32+ image."""

    def __init__(self, data):
        self.data = data
        if len(data) < 0x40 or data[:2] != b'MZ':
            raise PEError('not a PE file (no MZ header)')
        pe = _u('<I', data, 0x3c)[0]
        if data[pe:pe + 4] != b'PE\0\0':
            raise PEError('not a PE file (no PE signature)')
        nsec, optsize = _u('<H', data, pe + 6)[0], _u('<H', data, pe + 20)[0]
        opt = pe + 24
        magic = _u('<H', data, opt)[0]
        if magic == 0x10b:
            self.bits, dd, self.flag = 32, opt + 96, 1 << 31
        elif magic == 0x20b:
            self.bits, dd, self.flag = 64, opt + 112, 1 << 63
        else:
            raise PEError(f'unknown optional header magic 0x{magic:x}')
        self.headers = _u('<I', data, opt + 60)[0]
        self.dir_count = min(_u('<I', data, dd - 4)[0], 16)
        if dd + 8 * self.dir_count > opt + optsize:
            raise PEError('data directories overflow the optional header')
        self.dd = dd
        if nsec > MAX_SECTIONS:
            raise PEError(f'{nsec} sections')
        self.sections = []
        for i in range(nsec):
            _, vsize, va, rawsize, rawptr = _u('<8sIIII', data, opt + optsize + 40 * i)
            self.sections.append((va, vsize, rawptr, rawsize))

    def directory(self, index):
        if index >= self.dir_count:
            return 0, 0
        return _u('<II', self.data, self.dd + 8 * index)

    def off(self, rva):
        for va, vsize, rawptr, rawsize in self.sections:
            if va <= rva < va + max(vsize, rawsize):
                if rva - va < rawsize:
                    return rawptr + rva - va
                break
        if rva < self.headers:
            return rva
        raise PEError(f'RVA 0x{rva:x} is not backed by file data')

    def cstr(self, rva, limit=1024):
        o = self.off(rva)
        end = self.data.find(b'\0', o, o + limit)
        if end < 0:
            raise PEError(f'unterminated string at RVA 0x{rva:x}')
        return bytes(self.data[o:end]).decode('ascii', 'replace')

    def exports(self):
        """-> {'names': {name: forwarder target or None}, 'ordinals': set of exported ordinals}."""
        rva, size = self.directory(0)
        result = {'names': {}, 'ordinals': set()}
        if not rva:
            return result
        _, _, _, _, _, base, nfunc, nnames, aof, aon, aono = _u('<IIHHIIIIIII', self.data, self.off(rva))
        if nfunc > MAX_EXPORTS or nnames > MAX_EXPORTS:
            raise PEError(f'export table too large ({nfunc} functions, {nnames} names)')
        funcs = _u(f'<{nfunc}I', self.data, self.off(aof)) if nfunc else ()
        name_rvas = _u(f'<{nnames}I', self.data, self.off(aon)) if nnames else ()
        indexes = _u(f'<{nnames}H', self.data, self.off(aono)) if nnames else ()
        result['ordinals'] = {base + i for i, f in enumerate(funcs) if f}
        for name_rva, idx in zip(name_rvas, indexes):
            if idx >= nfunc:
                raise PEError(f'export name index {idx} is outside {nfunc} functions')
            target = self.cstr(funcs[idx]) if rva <= funcs[idx] < rva + size else None
            result['names'][self.cstr(name_rva)] = target
        return result

    def _thunks(self, rva):
        step, fmt = (8, '<Q') if self.bits == 64 else (4, '<I')
        o = self.off(rva)
        for i in range(MAX_THUNKS):
            entry = _u(fmt, self.data, o + step * i)[0]
            if not entry:
                return
            yield (entry & 0xffff) if entry & self.flag else self.cstr((entry & ~self.flag) + 2)
        raise PEError('import thunk table does not end')

    def imports(self):
        """-> [(dll lowercase, symbol name or int ordinal)] from direct and delay import tables."""
        found = []
        rva, _ = self.directory(1)
        if rva:
            o = self.off(rva)
            for i in range(MAX_DESCRIPTORS):
                oft, _, _, name, ft = _u('<IIIII', self.data, o + 20 * i)
                if not name:
                    break
                dll = self.cstr(name).lower()
                found += [(dll, s) for s in self._thunks(oft or ft)]
            else:
                raise PEError('import descriptor table does not end')
        rva, _ = self.directory(13)
        if rva:
            o = self.off(rva)
            for i in range(MAX_DESCRIPTORS):
                attrs, name, _, _, int_rva = _u('<IIIII', self.data, o + 32 * i)
                if not name:
                    break
                if not attrs & 1:
                    raise PEError('delay-import descriptor uses virtual addresses (unsupported)')
                found += [(self.cstr(name).lower(), s) for s in self._thunks(int_rva)]
            else:
                raise PEError('delay-import descriptor table does not end')
        return found


def _open(path, fn):
    with open(path, 'rb') as f:
        if os.fstat(f.fileno()).st_size == 0:
            raise PEError('empty file')
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            return fn(PE(m))


def read_exports(path):
    return _open(path, lambda pe: (pe.bits, pe.exports()))


def read_steam_imports(path):
    """-> (bits, set of symbol names and int ordinals imported from steam_api64.dll / steam_api.dll)."""
    bits, imports = _open(path, lambda pe: (pe.bits, pe.imports()))
    return bits, {sym for dll, sym in imports if STEAM_DLL.match(dll)}


def parse_llvm_exports(text):
    """Export names from `llvm-readobj --coff-exports` output."""
    return set(re.findall(r'^\s*Name: (\S+)\s*$', '\n'.join(re.findall(r'Export \{(.*?)\n\s*\}', text, re.S)), re.M))


def cross_check(path, names):
    exe = shutil.which('llvm-readobj')
    if not exe:
        return {'available': False}
    proc = subprocess.run([exe, '--coff-exports', os.path.abspath(path)], capture_output=True, text=True,
                          timeout=60, check=False)
    if proc.returncode:
        return {'available': False, 'error': proc.stderr.strip()[:200]}
    theirs = parse_llvm_exports(proc.stdout)
    return {'available': True, 'agree': theirs == set(names),
            'only_python': sorted(set(names) - theirs), 'only_llvm': sorted(theirs - set(names))}


def audit_profile(exports, profile):
    core, signaling = PROFILES[profile]
    names = exports['names']
    return {
        'present': sorted(n for n in core + signaling if n in names),
        'missing_core': [n for n in core if n not in names],
        'missing_signaling': [n for n in signaling if n not in names],
    }


def game_files(pes, dirs):
    """[(path, explicit)]: --game-pe files, then .exe/.dll files under each --game-dir (symlinks skipped)."""
    files = [(p, True) for p in pes]
    for d in dirs:
        if not os.path.isdir(d):
            raise OSError(f'{d}: not a directory')
        for root, subdirs, names in os.walk(d):
            subdirs.sort()
            for n in sorted(names):
                p = os.path.join(root, n)
                if n.lower().endswith(('.exe', '.dll')) and not STEAM_DLL.match(n) and not os.path.islink(p):
                    files.append((p, False))
    return files


def audit_game(exports, provider_bits, files):
    """Diff the steam_api imports of `files` against the provider. A bad --game-pe raises, a bad file in a dir is skipped."""
    matched, missing, used, skipped, warnings = set(), set(), [], [], []
    for path, explicit in files:
        try:
            bits, syms = read_steam_imports(path)
        except (PEError, OSError) as exc:
            if explicit:
                raise PEError(f'{path}: {exc}') from exc
            skipped.append(f'{path}: {exc}')
            continue
        if not syms:
            continue
        used.append({'path': path, 'bits': bits, 'steam_imports': len(syms)})
        if bits != provider_bits:
            warnings.append(f'{path} is PE{bits} but the provider is PE{provider_bits}')
        for sym in syms:
            ok = sym in exports['ordinals'] if isinstance(sym, int) else sym in exports['names']
            (matched if ok else missing).add(f'#{sym}' if isinstance(sym, int) else sym)
    return {'scanned': len(files), 'importing_steam_api': used, 'matched': sorted(matched),
            'missing_from_provider': sorted(missing), 'skipped': skipped, 'warnings': warnings}


def render(r):
    p = r['provider']
    lines = [f"provider: {p['path']} (PE{p['bits']}, {p['named_exports']} named exports, {len(p['forwarded'])} forwarded)",
             f"profile: {r['profile']}"]
    for key in ('present', 'missing_core', 'missing_signaling'):
        lines += [f'{key} ({len(r[key])}):'] + [f'  {n}' for n in r[key]]
    forwarded = [n for n in r['present'] if n in p['forwarded']]
    if forwarded:
        lines += ['forwarded (counted as present):'] + [f"  {n} -> {p['forwarded'][n]}" for n in forwarded]
    if r['missing_core'] or r['missing_signaling']:
        lines.append('note: required exports are missing' + ('' if r['strict'] else ' (reported only; --strict makes this fail)'))
    g = r.get('game')
    if g:
        lines.append(f"game: scanned {g['scanned']} file(s), {len(g['importing_steam_api'])} import from steam_api")
        for key in ('matched', 'missing_from_provider'):
            lines += [f'{key} ({len(g[key])}):'] + [f'  {n}' for n in g[key]]
        lines += [f'warning: {w}' for w in g['warnings']] + [f'skipped: {s}' for s in g['skipped']]
        if not g['importing_steam_api']:
            lines.append('note: no direct or delay imports from steam_api found (managed P/Invoke and GetProcAddress are not visible here)')
    c = r.get('cross_check')
    if c:
        lines.append('cross-check llvm-readobj: ' + ('unavailable' if not c['available'] else 'agree' if c['agree'] else
                     f"DISAGREE only_python={c['only_python']} only_llvm={c['only_llvm']}"))
    lines.append(f"note: {CLAIM}")
    return '\n'.join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description='Static export/import table diff for a Steam API provider DLL (issue #180).')
    ap.add_argument('provider', help='steam_api64.dll or steam_api.dll')
    ap.add_argument('--profile', choices=sorted(PROFILES), default='megabonk')
    ap.add_argument('--strict', action='store_true', help='exit 1 when a required profile export is missing')
    ap.add_argument('--game-pe', action='append', default=[], metavar='PATH', help='game exe or dll to diff (repeatable)')
    ap.add_argument('--game-dir', action='append', default=[], metavar='DIR', help='diff every .exe/.dll under DIR (repeatable)')
    ap.add_argument('--cross-check', action='store_true', help='also compare export names with llvm-readobj if installed')
    ap.add_argument('--json', action='store_true', help='print machine-readable JSON instead of text')
    args = ap.parse_args(argv)
    try:
        bits, exports = read_exports(args.provider)
        result = {'tool': 'check-steam-provider-exports', 'claim': CLAIM, 'profile': args.profile, 'strict': args.strict,
                  'provider': {'path': args.provider, 'bits': bits, 'named_exports': len(exports['names']),
                               'forwarded': {n: t for n, t in sorted(exports['names'].items()) if t}}}
        result.update(audit_profile(exports, args.profile))
        failed = args.strict and bool(result['missing_core'] or result['missing_signaling'])
        if args.game_pe or args.game_dir:
            result['game'] = audit_game(exports, bits, game_files(args.game_pe, args.game_dir))
            failed = failed or bool(result['game']['missing_from_provider'])
        if args.cross_check:
            result['cross_check'] = cross_check(args.provider, exports['names'])
            failed = failed or result['cross_check'].get('agree') is False
    except (PEError, OSError) as exc:
        print(f'check-steam-provider-exports: {exc}', file=sys.stderr)
        return 2
    result['ok'] = not failed
    print(json.dumps(result, indent=2) if args.json else render(result))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
