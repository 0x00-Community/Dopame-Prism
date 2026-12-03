#!/usr/bin/env python3
# Cross-checks the worker's flat image codecs against Pillow (an independent encoder and decoder).
#   format-check.py <editor-worker> [tga|pnm|raw]...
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


def luma(rgb):
    rgb = rgb.astype(np.uint32)
    return ((30 * rgb[..., 0] + 59 * rgb[..., 1] + 11 * rgb[..., 2] + 50) // 100).astype(np.uint8)


def plain(magic, img, maxval):
    h, w = img.shape[:2]
    head = f'P{magic}\n# plain\n{w} {h}\n' + ('' if magic == 1 else f'{maxval}\n')
    values = img.reshape(h, -1)
    return (head + '\n'.join(' '.join(str(int(v)) for v in row) for row in values) + '\n').encode()


def pam(img, tupltype, maxval=255):
    h, w = img.shape[:2]
    depth = img.shape[2] if img.ndim == 3 else 1
    head = f'P7\nWIDTH {w}\nHEIGHT {h}\nDEPTH {depth}\nMAXVAL {maxval}\nTUPLTYPE {tupltype}\nENDHDR\n'.encode()
    return head + (img.astype('>u2') if maxval > 255 else img.astype(np.uint8)).tobytes()


def read_pam(blob):
    end = blob.index(b'ENDHDR\n') + 7
    fields = dict(line.split(' ', 1) for line in blob[:end].decode().splitlines()[1:-1])
    w, h, d, m = (int(fields[k]) for k in ('WIDTH', 'HEIGHT', 'DEPTH', 'MAXVAL'))
    data = np.frombuffer(blob[end:], '>u2' if m > 255 else np.uint8)
    return data.reshape(h, w, d), fields['TUPLTYPE'], m


def check_pnm(w):
    problems = []
    img = sample(53, 37, 11)
    flat = over_white(img)
    gray = luma(flat[..., :3])
    bits = np.where(gray >= 128, 255, 0).astype(np.uint8)
    wide = np.random.default_rng(3).integers(0, 65536, img.shape[:2] + (3,), dtype=np.uint16)
    thousand = (gray.astype(np.int64) * 1000 + 127) // 255

    def pillow_file(mode, array=None):
        buf = io.BytesIO()
        (Image.fromarray(array) if array is not None else Image.fromarray(flat[..., :3]).convert(mode)).save(buf, 'PPM')
        return buf.getvalue()

    cases = [('pillow P6', pillow_file('RGB'), 'rgb', None), ('pillow P5', pillow_file('L'), 'gray', None),
             ('pillow P4', pillow_file('1'), 'bitmap', None),
             ('pillow P5 16-bit', pillow_file('I;16', wide[..., 0]), 'gray', np.repeat((wide[..., :1] >> 8).astype(np.uint8), 3, 2)),
             ('plain P3', plain(3, flat[..., :3], 255), 'rgb', None),
             ('plain P2 maxval 1000', plain(2, thousand, 1000), 'gray', np.repeat(((thousand * 65535 + 500) // 1000 >> 8)[..., None], 3, 2).astype(np.uint8)),
             ('plain P1', plain(1, (bits == 0).astype(np.uint8), 1), 'bitmap', None),
             ('PAM RGB_ALPHA', pam(img, 'RGB_ALPHA'), 'rgb', img),
             ('PAM GRAYSCALE_ALPHA', pam(np.dstack([gray, img[..., 3]]), 'GRAYSCALE_ALPHA'), 'gray',
              np.dstack([gray, gray, gray, img[..., 3]])),
             ('PAM RGB 16-bit', pam(wide, 'RGB', 65535), 'rgb', np.dstack([(wide >> 8).astype(np.uint8), np.full(img.shape[:2], 255, np.uint8)]))]
    for label, blob, mode, expect in cases:
        opened = w.open(blob)
        got = w.composite(opened['document_id'], img.shape[1], img.shape[0])
        want = expect if expect is not None else pillow_rgba(blob)
        if want.shape[2] == 3:
            want = np.dstack([want, np.full(want.shape[:2], 255, np.uint8)])
        diff = worst_visible(got, want)
        ok = diff == 0 and opened['color_mode'] == mode
        if not ok:
            problems.append(f'{label}: worker max difference {diff}, color mode {opened["color_mode"]}')
        print(f'{"OK  " if ok else "FAIL"} {label}: {len(blob)} bytes, max difference {diff}, {opened["color_mode"]}, depth {w.call("document.snapshot", {"document_id": opened["document_id"]})[0].get("bit_depth")}')
        w.call('document.close', {'document_id': opened['document_id']})
    doc = make_document(w, img)
    shown = w.composite(doc, img.shape[1], img.shape[0])
    shown_flat = over_white(shown)
    for fmt in ('ppm', 'pgm', 'pbm', 'pam'):
        for ascii in ((False, True) if fmt != 'pam' else (False,)):
            blob, out = w.export(doc, {'format': fmt, 'ascii': ascii})
            if fmt == 'pam':
                data, tupltype, _ = read_pam(blob)
                diff = worst_visible(data, shown) if tupltype == 'RGB_ALPHA' else 999
            else:
                got = np.array(Image.open(io.BytesIO(blob)).convert('RGB'))
                g = luma(shown_flat[..., :3]).astype(int)
                want = {'ppm': shown_flat[..., :3], 'pgm': np.dstack([g] * 3).astype(np.uint8),
                        'pbm': np.dstack([np.where(g * 2 < 255, 0, 255).astype(np.uint8)] * 3)}[fmt]
                diff = worst(got, want)
            label = f'worker {fmt}{" ascii" if ascii else ""}'
            if diff:
                problems.append(f'{label}: Pillow vs worker max difference {diff}')
            print(f'{"OK  " if diff == 0 else "FAIL"} {label}: {len(blob)} bytes, max difference {diff}, report {out.get("export_report", {}).get("degraded")}')
    w.call('document.close', {'document_id': doc})
    deep = make_document(w, np.dstack([(wide >> 8).astype(np.uint8), np.full(img.shape[:2], 255, np.uint8)]))
    snap = w.call('document.snapshot', {'document_id': deep})[0]
    tx = {'schema_version': '1.0', 'transaction_id': 'deep', 'document_id': deep, 'expected_revision': snap['revision'],
          'origin': 'human', 'label': 'depth', 'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True},
          'operations': [{'op': 'image.mode', 'target_id': '', 'args': {'depth': 16}}]}
    w.call('edit.commit', {'document_id': deep, 'transaction': tx})
    blob, _ = w.export(deep, {'format': 'pam'})
    data, _, maxval = read_pam(blob)
    shown = w.composite(deep, img.shape[1], img.shape[0])
    diff = worst((data[..., :4] >> 8).astype(np.uint8), shown) if maxval == 65535 else 999
    for again in (blob, w.export(deep, {'format': 'ppm'})[0]):
        opened = w.open(again)
        depth = w.call('document.snapshot', {'document_id': opened['document_id']})[0]['bit_depth']
        diff = max(diff, worst(w.composite(opened['document_id'], img.shape[1], img.shape[0]), shown), 0 if depth == 16 else 999)
        w.call('document.close', {'document_id': opened['document_id']})
    if diff:
        problems.append(f'worker 16-bit pam/ppm: max difference {diff}')
    print(f'{"OK  " if diff == 0 else "FAIL"} worker 16-bit pam and ppm: maxval {maxval}, reopened at 16 bits, max difference {diff}')
    w.call('document.close', {'document_id': deep})
    return problems


def raw_file(planes, interleaved, little, header):
    data = planes.transpose(1, 2, 0) if interleaved else planes
    if data.dtype == np.uint16:
        data = data.astype('<u2' if little else '>u2')
    return bytes(header) + data.tobytes()


def check_raw(w):
    problems = []
    img = sample(45, 31, 5)
    h, wd = img.shape[:2]
    rng = np.random.default_rng(9)
    for depth in (8, 16):
        for interleaved in (True, False):
            for little in (False, True):
                planes = rng.integers(0, 256 if depth == 8 else 65536, (5, h, wd), dtype=np.uint8 if depth == 8 else np.uint16)
                blob = raw_file(planes, interleaved, little, b'\x7f' * 9)
                layout = {'width': wd, 'height': h, 'channels': 5, 'depth': depth, 'interleaved': interleaved,
                          'byte_order': 'ibm' if little else 'mac', 'header': 9}
                opened = w.open(blob, {'raw': layout})
                doc = opened['document_id']
                got = w.composite(doc, wd, h)
                hi = (planes >> 8).astype(np.uint8) if depth == 16 else planes
                diff = worst(got[..., :3], hi[:3].transpose(1, 2, 0))
                channels = w.call('document.snapshot', {'document_id': doc})[0]['channels']
                for k, ch in enumerate(channels):
                    _, data = w.call('channel.read', {'document_id': doc, 'channel_id': ch['id']})
                    diff = max(diff, worst(np.frombuffer(data, np.uint8).reshape(h, wd), hi[3 + k]))
                ok = diff == 0 and len(channels) == 2
                label = f'numpy raw {depth}-bit {"interleaved" if interleaved else "planar"} {"ibm" if little else "mac"}'
                if not ok:
                    problems.append(f'{label}: max difference {diff}, {len(channels)} alpha channels')
                print(f'{"OK  " if ok else "FAIL"} {label}: {len(blob)} bytes, max difference {diff}, {len(channels)} alpha channels')
                if depth == 16:
                    out, _ = w.export(doc, {'format': 'raw', 'interleaved': interleaved, 'byte_order': 'ibm' if little else 'mac', 'raw_header': 9})
                    again = raw_file(planes, interleaved, little, bytes(9))
                    alphas = np.repeat(hi[3:].astype(np.uint16)[..., None], 2, -1)
                    alphas = (alphas[..., 0] << 8) | alphas[..., 1]
                    expect = raw_file(np.concatenate([planes[:3], alphas]), interleaved, little, bytes(9))
                    same = out == expect
                    if not same:
                        problems.append(f'{label}: worker export differs from the numpy layout')
                    print(f'{"OK  " if same else "FAIL"} worker raw export of it: {len(out)} bytes, identical to numpy {same}')
                w.call('document.close', {'document_id': doc})
    doc = make_document(w, img)
    shown = over_white(w.composite(doc, wd, h))
    out, _ = w.export(doc, {'format': 'raw', 'interleaved': False})
    planes = np.frombuffer(out, np.uint8).reshape(3, h, wd)
    diff = worst(planes.transpose(1, 2, 0), shown[..., :3])
    if diff:
        problems.append(f'worker raw 8-bit planar: max difference {diff}')
    print(f'{"OK  " if diff == 0 else "FAIL"} worker raw 8-bit planar of a transparent layer: max difference {diff} against the composite over white')
    w.call('document.close', {'document_id': doc})
    return problems


CHECKS = {'tga': check_tga, 'pnm': check_pnm, 'raw': check_raw}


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
