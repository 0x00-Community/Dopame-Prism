#!/usr/bin/env python3
# Cross-checks the worker's flat image codecs against Pillow (an independent encoder and decoder).
#   format-check.py <editor-worker> [tga]...
# For each format: files written by Pillow are opened in the worker and compared with Pillow's own decode, and files
# exported by the worker are decoded by Pillow and compared with the worker's composite. Run it with the Python that
# has Pillow and numpy (the psd-tools venv, docs/native.md 12).
import hashlib
import io
import json
import struct
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

MAGIC = 0x31465044
CHUNK = 8 << 20


class Worker:
    def __init__(self, path):
        self.proc = subprocess.Popen([path, '--data-dir', tempfile.mkdtemp(prefix='format-check-')], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.seq = 0

    def call(self, method, payload, binary=b''):
        self.seq += 1
        body = json.dumps({'protocol_version': '1.0', 'request_id': f'f{self.seq}', 'method': method, 'payload': payload}).encode()
        self.proc.stdin.write(struct.pack('<III', MAGIC, len(body), len(binary)) + body + binary)
        self.proc.stdin.flush()
        magic, jlen, blen = struct.unpack('<III', self.proc.stdout.read(12))
        assert magic == MAGIC
        reply = json.loads(self.proc.stdout.read(jlen))
        data = self.proc.stdout.read(blen) if blen else b''
        if not reply.get('ok'):
            raise RuntimeError(f'{method}: {reply.get("error")}')
        return reply['result'], data

    def upload(self, data):
        asset = self.call('asset.begin', {'name': 'in.bin', 'size': len(data), 'chunk_bytes': CHUNK})[0]['asset_id']
        digests = []
        for at in range(0, len(data), CHUNK):
            part = data[at:at + CHUNK]
            digests.append(hashlib.sha256(part).digest())
            self.call('asset.chunk', {'asset_id': asset, 'offset': at, 'sha256': digests[-1].hex()}, part)
        self.call('asset.commit', {'asset_id': asset, 'chunks_sha256': hashlib.sha256(b''.join(digests)).hexdigest()})
        return asset

    def open(self, data, extra=None):
        asset = self.upload(data)
        try:
            return self.call('document.open', dict({'asset_id': asset}, **(extra or {})))[0]
        finally:
            self.call('asset.release', {'asset_id': asset})

    def composite(self, doc, w, h):
        _, data = self.call('composite.read', {'document_id': doc, 'rect': {'x': 0, 'y': 0, 'w': w, 'h': h}})
        return np.frombuffer(data, np.uint8).reshape(h, w, 4)

    def export(self, doc, payload):
        out = self.call('document.export', dict({'document_id': doc}, **payload))[0]
        blob = b''
        while len(blob) < out['size']:
            blob += self.call('asset.read', {'asset_id': out['asset_id'], 'offset': len(blob), 'length': CHUNK})[1]
        self.call('asset.release', {'asset_id': out['asset_id']})
        return blob, out


def sample(w, h, seed):
    rng = np.random.default_rng(seed)
    img = rng.integers(0, 256, (h, w, 4), dtype=np.uint8)
    img[: h // 2, : w // 3] = (200, 40, 10, 255)
    img[h // 2:, w // 3: 2 * w // 3, 3] = 0
    img[:, -5:] = (17, 220, 99, 128)
    return img


def over_white(rgba):
    a = rgba[..., 3:4].astype(np.uint32)
    rgb = (rgba[..., :3].astype(np.uint32) * a + 255 * (255 - a) + 127) // 255
    return np.concatenate([rgb.astype(np.uint8), np.full(rgba.shape[:2] + (1,), 255, np.uint8)], axis=2)


def worst(a, b):
    return int(np.abs(a.astype(int) - b.astype(int)).max()) if a.size else 0


def worst_visible(got, want):
    seen = want[..., 3] > 0
    return max(worst(got[..., 3], want[..., 3]), worst(got[seen][..., :3], want[seen][..., :3]))


def pillow_rgba(blob):
    return np.array(Image.open(io.BytesIO(blob)).convert('RGBA'))


def make_document(w, img):
    created = w.call('document.create', {'name': 'Check', 'width': img.shape[1], 'height': img.shape[0], 'background': 'transparent'})[0]
    doc = created['document_id']
    layer = created['nodes'][0]['id']
    tx = {'schema_version': '1.0', 'transaction_id': 'fill', 'document_id': doc, 'expected_revision': 0, 'origin': 'human',
          'label': 'pixels', 'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True},
          'operations': [{'op': 'pixels.paste', 'target_id': '',
                          'args': {'rect': {'x': 0, 'y': 0, 'w': img.shape[1], 'h': img.shape[0]}, 'name': 'Pixels'}},
                         {'op': 'layer.delete', 'target_id': layer, 'args': {}}]}
    w.call('edit.commit', {'document_id': doc, 'transaction': tx}, img.tobytes())
    return doc


def check_tga(w):
    problems = []
    img = sample(97, 61, 7)
    variants = [('RGB', {}), ('RGB', {'compression': 'tga_rle'}), ('RGBA', {}), ('RGBA', {'compression': 'tga_rle'}),
                ('L', {}), ('L', {'compression': 'tga_rle'}), ('LA', {}), ('P', {'compression': 'tga_rle'}),
                ('RGBA', {'orientation': 1}), ('RGB', {'orientation': 1, 'compression': 'tga_rle'})]
    for mode, params in variants:
        pil = Image.fromarray(img).convert(mode)
        buf = io.BytesIO()
        pil.save(buf, 'TGA', **params)
        blob = buf.getvalue()
        label = f'pillow {mode} {params}'
        opened = w.open(blob)
        got = w.composite(opened['document_id'], img.shape[1], img.shape[0])
        want = pillow_rgba(blob)
        diff = worst_visible(got, want)
        gray = opened['color_mode'] == 'gray'
        if diff > 0 or gray != mode.startswith('L'):
            problems.append(f'{label}: worker vs Pillow max difference {diff}, color mode {opened["color_mode"]}')
        print(f'{"OK  " if diff == 0 else "FAIL"} {label}: {len(blob)} bytes, max difference {diff}, {opened["color_mode"]}')
        w.call('document.close', {'document_id': opened['document_id']})
    doc = make_document(w, img)
    shown = w.composite(doc, img.shape[1], img.shape[0])
    for bits in (16, 24, 32):
        for rle in (False, True):
            blob, _ = w.export(doc, {'format': 'tga', 'tga_bits': bits, 'rle': rle})
            got = pillow_rgba(blob)
            limit = 1 if bits == 16 else 0
            if bits == 32:
                diff = worst_visible(got, shown)
            elif bits == 24:
                diff = worst(got, over_white(shown))
            else:
                q = ((shown[..., :3].astype(np.uint32) * 31 + 127) // 255)
                rgb = ((q << 3) | (q >> 2)).astype(np.uint8)
                diff = worst(got[..., :3], rgb)
            label = f'worker tga {bits} bit{" rle" if rle else ""}'
            if diff > limit:
                problems.append(f'{label}: Pillow vs worker max difference {diff}')
            print(f'{"OK  " if diff <= limit else "FAIL"} {label}: {len(blob)} bytes, Pillow decode max difference {diff}')
    w.call('document.close', {'document_id': doc})
    return problems


CHECKS = {'tga': check_tga}


def main():
    worker_path, names = sys.argv[1], sys.argv[2:] or list(CHECKS)
    w = Worker(worker_path)
    problems = []
    for name in names:
        problems += CHECKS[name](w)
    w.proc.stdin.close()
    w.proc.wait()
    print(f'{len(problems)} problems')
    for p in problems:
        print(f'  {p}')
    sys.exit(1 if problems else 0)


if __name__ == '__main__':
    main()
