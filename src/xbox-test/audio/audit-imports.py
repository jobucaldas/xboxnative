#!/usr/bin/env python3
"""Cross-check real audio imports with LLVM, pefile, saved evidence and routes.

This checks static imports only; it never claims native export availability or
infers a selected FMOD backend from an import list.
"""
import argparse
import csv
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
DEFAULT_SAVED_CSVS = (
    ROOT / 'runs/aud/audio-imports.csv',
    ROOT / 'research/u32c/megabonk-real-imports.csv',
)
DEFAULT_ROUTES_H = ROOT / 'src/xbox-test/audio/routes.h'


def audio(dll):
    return (dll in {'winmm.dll', 'ole32.dll', 'mmdevapi.dll', 'dsound.dll',
                    'audioses.dll', 'avrt.dll'} or dll.startswith('xaudio2_'))


def classify_winmm_symbol(symbol):
    """Classify a winmm.dll symbol into playback, capture, timer, or other."""
    if symbol.startswith('waveOut'):
        return 'waveOut'
    if symbol.startswith('waveIn'):
        return 'waveIn'
    if symbol.startswith('time'):
        return 'timer'
    return 'other'


def summarize_audio_imports(rows):
    """Group unique audio imports by DLL and winmm.dll category."""
    by_dll = {}
    for row in rows:
        if isinstance(row, dict):
            dll = row['dll'].strip().lower()
            symbol = row['symbol'].strip()
        elif len(row) == 3:
            _, dll, symbol = row
            dll = dll.strip().lower()
            symbol = symbol.strip()
        elif len(row) == 2:
            dll, symbol = row
            dll = dll.strip().lower()
            symbol = symbol.strip()
        else:
            raise ValueError(f'unexpected import row: {row!r}')
        if not audio(dll):
            continue
        by_dll.setdefault(dll, set()).add(symbol)

    winmm = {'waveOut': [], 'waveIn': [], 'timer': [], 'other': []}
    for symbol in sorted(by_dll.get('winmm.dll', ())):
        winmm[classify_winmm_symbol(symbol)].append(symbol)

    return {
        'by_dll': {dll: sorted(symbols) for dll, symbols in sorted(by_dll.items())},
        'winmm': winmm,
        'waveOut': len(winmm['waveOut']),
        'waveIn': len(winmm['waveIn']),
        'timer': len(winmm['timer']),
        'other': len(winmm['other']),
    }


def parse_route_symbols(routes_path=None):
    """Extract declared winmm.dll and ole32.dll route symbols from routes.h."""
    path = Path(routes_path) if routes_path else DEFAULT_ROUTES_H
    source = path.read_text(encoding='utf-8')
    routes = {}
    for dll, array in (('winmm.dll', 'wave_symbols'), ('ole32.dll', 'com_symbols')):
        match = re.search(rf'{array}\[\]=\{{(.*?)\}};', source, re.S)
        if not match:
            raise ValueError(f'{array} not found in {path}')
        routes[dll] = set(re.findall(r'"([^"]+)"', match.group(1)))
    return routes


def resolve_saved_csv(csv_path=None):
    if csv_path is not None:
        return Path(csv_path)
    for candidate in DEFAULT_SAVED_CSVS:
        if candidate.is_file():
            return candidate
    return DEFAULT_SAVED_CSVS[-1]


def load_saved_rows(csv_path):
    path = Path(csv_path)
    if not path.is_file():
        raise SystemExit(f'FAIL: saved CSV not found: {path}')
    with path.open(newline='', encoding='utf-8') as stream:
        reader = csv.DictReader(stream)
        fields = set(reader.fieldnames or ())
        if not {'dll', 'symbol'} <= fields:
            raise SystemExit(f'FAIL: CSV {path} must contain dll and symbol columns')
        rows = list(reader)
    if not rows:
        raise SystemExit(f'FAIL: CSV {path} has no rows')
    return rows, fields


def format_winmm_breakdown(summary):
    winmm = summary['winmm']
    timer_other = summary['timer'] + summary['other']
    lines = [
        (f"INFO: winmm.dll breakdown: waveOut={summary['waveOut']} "
         f"waveIn={summary['waveIn']} timer={summary['timer']} "
         f"other={summary['other']} timer/other={timer_other} "
         "(capture audited separately from playback)"),
    ]
    if winmm['waveOut']:
        lines.append(f"INFO: winmm.dll waveOut playback ({summary['waveOut']}): {', '.join(winmm['waveOut'])}")
    if winmm['waveIn']:
        lines.append(f"INFO: winmm.dll waveIn capture ({summary['waveIn']}): {', '.join(winmm['waveIn'])}")
    return lines


def check_routes(summary, routes):
    lines = []
    for dll in ('winmm.dll', 'ole32.dll'):
        declared = routes[dll]
        observed = set(summary['by_dll'].get(dll, ()))
        if not observed:
            raise SystemExit(f'FAIL: no {dll} imports found in audited data')
        unrouted = sorted(observed - declared)
        if unrouted:
            raise SystemExit(f'FAIL: {dll} route list missing observed imports: {unrouted}')
        lines.append(f'PASS: {dll} {len(observed)} unique symbols covered by route diagnostics ({len(declared)} declared)')
        extra = sorted(declared - observed)
        if extra:
            lines.append(f'INFO: {dll} additional non-CSV routes declared ({len(extra)}): {", ".join(extra)}')
    return lines


def scan_game_dir(game_dir):
    sys.path.insert(0, str(ROOT / 'src/tools/xbox'))
    from wine_gap import scan

    reader = next((p for name in ['llvm-readobj'] +
                   [f'llvm-readobj-{n}' for n in range(30, 13, -1)]
                   if (p := shutil.which(name))), None)
    if not reader:
        raise SystemExit('llvm-readobj required')
    images = sorted(p for p in game_dir.iterdir()
                    if p.suffix.lower() in {'.exe', '.dll'})
    if not images:
        raise SystemExit('no game PEs found')
    actual = set()
    for image in images:
        pairs = {(dll, symbol) for dll, symbol in scan([image]) if audio(dll)}
        dump = subprocess.run([reader, '--coff-imports', str(image)],
                              capture_output=True, text=True, check=True).stdout
        independent = set()
        for block in re.findall(r'(?:Delay)?Import \{(.*?)\n\}', dump, re.S):
            dll = re.search(r'^\s*Name: (\S+)', block, re.M).group(1).lower()
            if audio(dll):
                for symbol, ordinal in re.findall(r'^\s*Symbol: (.*?) \((\d+)\)$', block, re.M):
                    independent.add((dll, symbol if symbol else '#' + ordinal))
        if independent != pairs:
            raise SystemExit(f'FAIL: LLVM/pefile mismatch for {image.name}')
        actual.update((image.name, dll, symbol) for dll, symbol in pairs)
    return images, actual


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', nargs='?', type=Path, help='Local game install directory to scan')
    parser.add_argument('--saved-only', action='store_true',
                        help='Audit saved CSV imports against routes.h without scanning a game directory')
    parser.add_argument('--csv', type=Path, help='Override path to saved imports CSV')
    parser.add_argument('--routes', type=Path, help='Override path to routes.h')
    args = parser.parse_args(argv)

    if args.saved_only and args.game is not None:
        parser.error('cannot combine game directory with --saved-only')
    if not args.saved_only and args.game is None:
        parser.error('game directory or --saved-only is required')

    csv_path = resolve_saved_csv(args.csv)
    saved_rows, saved_fields = load_saved_rows(csv_path)
    routes = parse_route_symbols(args.routes)

    if args.saved_only:
        summary = summarize_audio_imports(saved_rows)
        for line in format_winmm_breakdown(summary):
            print(line)
        for line in check_routes(summary, routes):
            print(line)
        total = sum(len(syms) for syms in summary['by_dll'].values())
        print(f'PASS: {total} unique saved audio imports ({csv_path.name}) match routes; no execution claim')
        return 0

    images, actual = scan_game_dir(args.game)
    if 'image' in saved_fields:
        saved = {(r['image'], r['dll'].strip().lower(), r['symbol'].strip())
                 for r in saved_rows if audio(r['dll'].strip().lower())}
        if actual != saved:
            raise SystemExit(f'FAIL: saved imports differ: added={sorted(actual - saved)} removed={sorted(saved - actual)}')
    else:
        actual_pairs = {(dll, symbol) for _, dll, symbol in actual}
        saved_pairs = {(r['dll'].strip().lower(), r['symbol'].strip())
                       for r in saved_rows if audio(r['dll'].strip().lower())}
        if actual_pairs != saved_pairs:
            raise SystemExit(
                f'FAIL: saved imports differ: added={sorted(actual_pairs - saved_pairs)} '
                f'removed={sorted(saved_pairs - actual_pairs)}'
            )

    summary = summarize_audio_imports(actual)
    for line in format_winmm_breakdown(summary):
        print(line)
    for line in check_routes(summary, routes):
        print(line)
    print(f'PASS: {len(images)} PEs; LLVM/pefile/saved audio imports agree; no execution claim')
    return 0


if __name__ == '__main__':
    sys.exit(main())
