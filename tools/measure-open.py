#!/usr/bin/env python3 -I
# Opens and exports an image through a worker binary over its stdio frame protocol (docs/protocol.md §1):
#   tools/measure-open.py <editor-worker> <image> [--inline] [--chunk MiB] [--export png,jpeg]
# --inline uses document.open_png with the whole file in one frame (workers without the asset methods).
# Prints worker_ms per step, the worker's footprint after each step and its peak RSS.
import argparse
import hashlib
import json
import os
import resource
import struct
import subprocess
import sys
import tempfile
import time

MAGIC = 0x31465044


def footprint(pid):
    out = subprocess.run(['footprint', str(pid)], capture_output=True, text=True).stdout
    for line in out.splitlines():
        if 'Footprint:' in line:
            return line.split('Footprint:')[1].split('(')[0].strip()
    return '?'


class Worker:
    def __init__(self, path):
        self.dir = tempfile.mkdtemp(prefix='measure-open-')
        self.proc = subprocess.Popen([path, '--data-dir', self.dir], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.seq = 0

    def call(self, method, payload, binary=b''):
        self.seq += 1
        body = json.dumps({'protocol_version': '1.0', 'request_id': f'm{self.seq}', 'method': method, 'payload': payload}).encode()
        self.proc.stdin.write(struct.pack('<III', MAGIC, len(body), len(binary)) + body)
        self.proc.stdin.write(binary)
        self.proc.stdin.flush()
        head = self.proc.stdout.read(12)
        magic, jlen, blen = struct.unpack('<III', head)
        assert magic == MAGIC
        reply = json.loads(self.proc.stdout.read(jlen))
        data = self.proc.stdout.read(blen) if blen else b''
        if not reply.get('ok'):
            raise SystemExit(f'{method} failed: {reply.get("error")}')
        return reply, data

    def close(self):
        self.proc.stdin.close()
        self.proc.wait()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('worker')
    ap.add_argument('image')
    ap.add_argument('--inline', action='store_true')
    ap.add_argument('--chunk', type=int, default=8)
    ap.add_argument('--export', default='png,jpeg')
    ap.add_argument('--vmmap', action='store_true')
    ap.add_argument('--hold', type=float, default=0)
    ap.add_argument('--save', default='')
    args = ap.parse_args()
    size = os.path.getsize(args.image)
    w = Worker(args.worker)
    w.call('session.handshake', {'client': 'measure-open', 'protocol_versions': ['1.0']})
    rows = []
    name = os.path.basename(args.image)
    t0 = time.perf_counter()
    if args.inline:
        with open(args.image, 'rb') as f:
            data = f.read()
        reply, _ = w.call('document.open_png', {'name': name}, data)
        rows.append(('document.open_png', reply['worker_ms'], footprint(w.proc.pid)))
        del data
    else:
        chunk = args.chunk << 20
        begun, _ = w.call('asset.begin', {'name': name, 'size': size, 'chunk_bytes': chunk})
        asset = begun['result']['asset_id']
        digests = []
        upload_ms = 0.0
        with open(args.image, 'rb') as f:
            offset = 0
            while offset < size:
                part = f.read(chunk)
                digest = hashlib.sha256(part).digest()
                digests.append(digest)
                reply, _ = w.call('asset.chunk', {'asset_id': asset, 'offset': offset, 'sha256': digest.hex()}, part)
                upload_ms += reply['worker_ms']
                offset += len(part)
        rows.append((f'asset.chunk x{len(digests)} (sum)', upload_ms, footprint(w.proc.pid)))
        reply, _ = w.call('asset.commit', {'asset_id': asset, 'chunks_sha256': hashlib.sha256(b''.join(digests)).hexdigest()})
        rows.append(('asset.commit', reply['worker_ms'], footprint(w.proc.pid)))
        reply, _ = w.call('document.open', {'name': name, 'asset_id': asset})
        rows.append(('document.open', reply['worker_ms'], footprint(w.proc.pid)))
        w.call('asset.release', {'asset_id': asset})
    doc = reply['result']['document_id']
    open_wall = (time.perf_counter() - t0) * 1000
    for fmt in [f for f in args.export.split(',') if f]:
        if args.inline:
            if fmt != 'png':
                continue
            reply, data = w.call('document.export_png', {'document_id': doc})
            rows.append(('document.export_png', reply['worker_ms'], footprint(w.proc.pid)))
            continue
        reply, _ = w.call('document.export', {'document_id': doc, 'format': fmt})
        out = reply['result']
        rows.append((f'document.export {fmt} ({out["size"] / 2**20:.1f} MiB)', reply['worker_ms'], footprint(w.proc.pid)))
        read_ms = 0.0
        got = 0
        saved = open(os.path.join(args.save, f'export.{fmt}'), 'wb') if args.save else None
        while got < out['size']:
            r, data = w.call('asset.read', {'asset_id': out['asset_id'], 'offset': got, 'length': 16 << 20})
            read_ms += r['worker_ms']
            got += len(data)
            if saved:
                saved.write(data)
        if saved:
            saved.close()
        rows.append((f'asset.read {fmt} (sum)', read_ms, footprint(w.proc.pid)))
        w.call('asset.release', {'asset_id': out['asset_id']})
    w.call('document.close', {'document_id': doc})
    rows.append(('document.close', 0.0, footprint(w.proc.pid)))
    if args.hold:
        print(f'holding worker pid {w.proc.pid} for {args.hold} s', flush=True)
        time.sleep(args.hold)
    if args.vmmap:
        out = subprocess.run(['vmmap', '--summary', str(w.proc.pid)], capture_output=True, text=True).stdout
        print('\n'.join(l for l in out.splitlines() if l.startswith('MALLOC') or 'footprint' in l))
    w.close()
    peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    print(f'{os.path.basename(args.worker)} {name} {size / 2**20:.1f} MiB open wall {open_wall:.0f} ms')
    for label, ms, fp in rows:
        print(f'  {label:<38} {ms:9.1f} ms   footprint {fp}')
    print(f'  peak RSS {peak / 2**20:.0f} MiB')


if __name__ == '__main__':
    main()
