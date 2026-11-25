#!/usr/bin/env python3
import argparse
import hashlib
import json
import logging
import os
import signal
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from psd_tools import PSDImage

ROOT = Path(__file__).resolve().parent.parent
PIN = ROOT / 'tools' / 'psd-corpus.sha256'
FLOORS = ROOT / 'native' / 'tests' / 'fixtures' / 'psd-floors.json'
DEFAULT_CORPUS = Path(os.environ.get('PSD_CORPUS', Path.home() / '.cache' / 'dopame' / 'psd-tools-96eb134'))
MAGIC = 0x31465044
CHUNK = 8 << 20
TIMEOUT = 120


class WorkerDied(Exception):
    pass


class Worker:
    def __init__(self, path):
        self.path = path
        self.start()

    def start(self):
        self.proc = subprocess.Popen([self.path, '--data-dir', tempfile.mkdtemp(prefix='psd-oracle-')],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.seq = 0

    def restart(self):
        self.proc.kill()
        self.proc.wait()
        self.start()

    def read(self, n):
        data = self.proc.stdout.read(n)
        if len(data) != n:
            raise WorkerDied('the worker exited')
        return data

    def call(self, method, payload, binary=b''):
        self.seq += 1
        body = json.dumps({'protocol_version': '1.0', 'request_id': f'o{self.seq}', 'method': method, 'payload': payload}).encode()
        try:
            self.proc.stdin.write(struct.pack('<III', MAGIC, len(body), len(binary)) + body + binary)
            self.proc.stdin.flush()
        except BrokenPipeError as e:
            raise WorkerDied('the worker exited') from e
        magic, jlen, blen = struct.unpack('<III', self.read(12))
        assert magic == MAGIC
        reply = json.loads(self.read(jlen))
        data = self.read(blen) if blen else b''
        if not reply.get('ok'):
            raise RuntimeError(f'{method}: {reply.get("error", {}).get("message", reply.get("error"))}')
        return reply['result'], data

    def upload(self, data, name):
        asset = self.call('asset.begin', {'name': name, 'size': len(data), 'chunk_bytes': CHUNK})[0]['asset_id']
        for at in range(0, len(data), CHUNK):
            part = data[at:at + CHUNK]
            self.call('asset.chunk', {'asset_id': asset, 'offset': at, 'sha256': hashlib.sha256(part).hexdigest()}, part)
        self.call('asset.commit', {'asset_id': asset})
        return asset

    def composite(self, doc, w, h):
        out = np.zeros((h, w, 4), np.uint8)
        band = max(1, (16 << 20) // max(1, w * 4))
        for y in range(0, h, band):
            rows = min(band, h - y)
            result, data = self.call('composite.read', {'document_id': doc, 'rect': {'x': 0, 'y': y, 'w': w, 'h': rows}})
            r = result['rect']
            out[r['y']:r['y'] + r['h'], r['x']:r['x'] + r['w']] = np.frombuffer(data, np.uint8).reshape(r['h'], r['w'], 4)
        return out


def on_white(rgba):
    a = rgba[..., 3:4].astype(np.int32)
    return (rgba[..., :3].astype(np.int32) * a + 255 * (255 - a) + 127) // 255


def oracle(path):
    try:
        psd = PSDImage.open(path)
        if not psd.has_preview():
            return None, 'no merged image'
        image = psd.topil()
    except Exception as e:
        return None, f'psd-tools: {type(e).__name__}: {e}'
    if image is None:
        return None, 'psd-tools cannot decode the merged image'
    has_alpha = 'A' in image.getbands()
    arr = np.array(image.convert('RGBA'))
    return (arr, has_alpha), None


def measure(worker, path):
    ref, why = oracle(path)
    if ref is None:
        return {'status': 'no-oracle', 'note': why}
    arr, has_alpha = ref
    h, w = arr.shape[:2]
    source = worker.upload(path.read_bytes(), path.name)
    try:
        opened, _ = worker.call('document.open', {'asset_id': source})
    except RuntimeError as e:
        return {'status': 'no-open', 'note': str(e)}
    finally:
        worker.call('asset.release', {'asset_id': source})
    doc = opened['document_id']
    report = opened.get('import_report', {})
    try:
        if (opened['width'], opened['height']) != (w, h):
            return {'status': 'size', 'note': f'{opened["width"]}x{opened["height"]} vs {w}x{h}'}
        ours = worker.composite(doc, w, h)
    finally:
        worker.call('document.close', {'document_id': doc})
    diff = np.abs(on_white(ours) - on_white(arr)).max(axis=2)
    if has_alpha:
        diff = np.maximum(diff, np.abs(ours[..., 3].astype(np.int32) - arr[..., 3].astype(np.int32)))
    n = diff.size
    return {'status': 'ok', 'w': w, 'h': h, 'within1': float((diff <= 1).sum()) / n, 'within3': float((diff <= 3).sum()) / n,
            'max': int(diff.max()), 'lost': len(report.get('lost', [])), 'degraded': len(report.get('degraded', []))}


def check_pin(corpus):
    problems = []
    names = []
    for line in PIN.read_text().splitlines():
        if not line.strip():
            continue
        digest, name = line.split(None, 1)
        names.append(name)
        f = corpus / name
        if not f.is_file():
            problems.append(f'{name}: missing')
        elif hashlib.sha256(f.read_bytes()).hexdigest() != digest:
            problems.append(f'{name}: sha256 differs from the pin')
    return names, problems


class Timeout(Exception):
    pass


def alarm(signum, frame):
    raise Timeout()


def main():
    ap = argparse.ArgumentParser(description='Compares the worker composite of every PSD in the corpus pinned by '
                                 'tools/psd-corpus.sha256 with the merged image stored in the file (both on white). '
                                 'A file passes when every pixel is within 3.')
    ap.add_argument('worker')
    ap.add_argument('--corpus', type=Path, default=DEFAULT_CORPUS)
    ap.add_argument('--floors', type=Path, default=FLOORS)
    ap.add_argument('--update-floors', action='store_true')
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--json', type=Path)
    ap.add_argument('--quiet', action='store_true', help='print only the summary and floor failures')
    args = ap.parse_args()
    logging.disable(logging.CRITICAL)
    names, problems = check_pin(args.corpus)
    if problems:
        print(f'psd oracle: {args.corpus} does not match {PIN.name}:')
        for p in problems[:20]:
            print(f'  {p}')
        sys.exit(1)
    if args.only:
        names = [n for n in names if n in args.only]
    worker = Worker(args.worker)
    signal.signal(signal.SIGALRM, alarm)
    results = {}
    for name in names:
        signal.alarm(TIMEOUT)
        try:
            results[name] = measure(worker, args.corpus / name)
        except Timeout:
            results[name] = {'status': 'timeout', 'note': f'no answer within {TIMEOUT} s'}
            worker.restart()
        except WorkerDied as e:
            results[name] = {'status': 'crash', 'note': str(e)}
            worker.restart()
        except Exception as e:
            results[name] = {'status': 'error', 'note': f'{type(e).__name__}: {e}'}
        finally:
            signal.alarm(0)
        r = results[name]
        if args.quiet:
            continue
        if r['status'] == 'ok':
            mark = 'PASS' if r['max'] <= 3 else 'diff'
            print(f'{mark} {name:42} {r["w"]:>5}x{r["h"]:<5} ≤1 {100 * r["within1"]:7.3f}%  ≤3 {100 * r["within3"]:7.3f}%  '
                  f'max {r["max"]:3}  lost {r["lost"]}  degraded {r["degraded"]}')
        else:
            print(f'{r["status"]:4} {name:42} {r.get("note", "")}')
    worker.proc.stdin.close()
    worker.proc.wait()
    measured = [r for r in results.values() if r['status'] == 'ok']
    opened = len(measured) + sum(1 for r in results.values() if r['status'] == 'size')
    passed = sum(1 for r in measured if r['max'] <= 3)
    near = sum(1 for r in measured if r['within3'] >= 0.99)
    without = sum(1 for r in results.values() if r['status'] == 'no-oracle')
    print(f'psd oracle: {len(results)} files, {without} without a merged image; opened {opened}, '
          f'within 3 everywhere {passed} of {len(measured)} compared ({near} with at least 99% of pixels within 3)')
    if args.json:
        args.json.write_text(json.dumps(results, indent=1, sort_keys=True))
    if args.only:
        return
    floors = json.loads(args.floors.read_text()) if args.floors.is_file() else {'opened': 0, 'within3': 0}
    failed = False
    for key, value in (('opened', opened), ('within3', passed)):
        if value < floors.get(key, 0):
            print(f'psd oracle: {key} {value} is below its floor {floors[key]} ({args.floors.name})')
            failed = True
        elif value > floors.get(key, 0) and not args.update_floors:
            print(f'psd oracle: {key} {value} is above its floor {floors[key]}; raise it with --update-floors')
    if args.update_floors and not failed:
        raised = {**floors, 'opened': max(opened, floors.get('opened', 0)), 'within3': max(passed, floors.get('within3', 0))}
        args.floors.write_text(json.dumps(raised, indent=2) + '\n')
        print(f'psd oracle: floors now opened {raised["opened"]}, within3 {raised["within3"]}')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
