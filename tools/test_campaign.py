#!/usr/bin/env python3
"""Bounded native campaign replay with disposable saves and exact resource checks."""
import argparse
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DISC = ROOT / 'scratch/disc'
INI = DISC / 'PSP_GAME/USRDIR/GAME_FR.INI'
BIN = ROOT / 'dev/psp/build/native-resistance/profiles/web/pspweb_resistance'
REPLAY = ROOT / 'developer-replay.pspr'
SOURCE_MS = Path.home() / '.local/share/resistance-recomp/m14-ppsspp-validation/ms0'
EXPECTED_SHA = '333a06ec8d881c6ad268ad5295ccd667f23642cbce54e4db4a862d394bb06898'


def inventory():
    text = INI.read_text(errors='replace')
    return {(int(e), int(c)): f'{parent}/{mission}' for e, c, parent, mission in
            re.findall(r'^CHAP_SOLO_(\d+)_(\d+)\s*=\s*(\w+)\\(\w+)', text, re.M)}


def replay_info():
    data = REPLAY.read_bytes()
    if len(data) < 40 or data[:8] != b'PSPRPLY\0':
        raise ValueError('invalid source replay')
    version, header, record, count = struct.unpack_from('<IIII', data, 8)
    if (version, header, record) != (1, 40, 8) or len(data) != 40 + count * 8:
        raise ValueError('unsupported source replay')
    return count


def run_one(episode, chapter, resource, output, timeout, scale):
    label = f'e{episode:02d}-c{chapter:02d}'
    dest = output / label
    dest.mkdir(parents=True, exist_ok=True)
    ms = dest / 'ms0'
    if ms.exists():
        raise FileExistsError(f'{ms} already exists; select a fresh --output directory')
    shutil.copytree(SOURCE_MS, ms)
    # The recorded input is preserved exactly. It has only been observed loading
    # ROTER_D1; selector edits need a verified menu-frame boundary before use.
    cmd = [str(BIN), str(DISC / 'PSP_GAME/USRDIR/RS.PRX'), '--disc', str(DISC),
           '--ms', str(ms), '--window', '--checkpoint', str(REPLAY),
           '--scale', str(scale), '--budget', '25']
    start = time.monotonic()
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, errors='replace', timeout=timeout)
        log = proc.stdout + proc.stderr
        exit_status = proc.returncode
        timed_out = False
    except subprocess.TimeoutExpired as exc:
        out = exc.stdout or b''
        err = exc.stderr or b''
        log = out.decode(errors='replace') + err.decode(errors='replace')
        exit_status = None
        timed_out = True
    (dest / 'run.log').write_text(log)
    marker = f'GAMEDATA/SINGLE/{resource}/'
    requested = marker in log
    result = {
        'episode': episode, 'chapter': chapter, 'resource': resource,
        'resource_requested': requested,
        'mission_loaded': False, 'interactive_gameplay': False,
        'screenshot': None,
        'guest_faults': [line for line in log.splitlines() if 'fatal guest' in line.lower() or 'guest memory fault' in line.lower()],
        'resource_errors': [line for line in log.splitlines() if '[io]' in line and resource in line and 'failed' in line],
        'audio_warnings': log.count("Lib wave didn't take all of our last submit"),
        'exit_status': exit_status, 'timed_out': timed_out,
        'seconds': round(time.monotonic() - start, 2),
        'route_status': 'UNVERIFIED: source replay has no validated selector edit points',
        'command': cmd,
    }
    (dest / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--all', action='store_true')
    target.add_argument('--list', action='store_true')
    target.add_argument('--episode', type=int)
    parser.add_argument('--chapter', type=int)
    parser.add_argument('--timeout', type=int, default=60)
    parser.add_argument('--scale', type=int, choices=[1, 2, 3, 4, 6, 8], default=2)
    parser.add_argument('--output', type=Path, default=Path.home() / '.local/share/resistance-recomp/campaign-runs')
    args = parser.parse_args()
    chapters = inventory()
    if args.list:
        for (episode, chapter), resource in chapters.items():
            print(f'{episode}:{chapter} {resource}')
        return 0
    if args.timeout < 1 or (args.episode is not None and args.chapter is None):
        parser.error('positive --timeout and --chapter with --episode are required')
    selected = chapters.items() if args.all else [((args.episode, args.chapter), chapters.get((args.episode, args.chapter)))]
    if any(resource is None for _, resource in selected):
        parser.error('episode/chapter absent from GAME_FR.INI')
    if hashlib.sha256(BIN.read_bytes()).hexdigest() != EXPECTED_SHA:
        parser.error('native executable checksum differs from requested baseline')
    replay_info()
    if not (SOURCE_MS / 'PSP/SAVEDATA/UCES011840000/PARAM.SFO').is_file():
        parser.error('isolated UCES01184 profile not found')
    args.output.mkdir(parents=True, exist_ok=True)
    results = []
    for (episode, chapter), resource in selected:
        print(f'running {episode}:{chapter} {resource}', flush=True)
        results.append(run_one(episode, chapter, resource, args.output, args.timeout, args.scale))
        print(json.dumps(results[-1], indent=2), flush=True)
    (args.output / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    return 0 if all(r['mission_loaded'] for r in results) else 1


if __name__ == '__main__':
    sys.exit(main())
