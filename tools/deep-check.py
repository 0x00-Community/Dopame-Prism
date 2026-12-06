#!/usr/bin/env python3
# Checks that 16-bit edits change only the samples inside their write mask, on files the worker exports.
#   deep-check.py <editor-worker> [--json out.json]
# A 512 x 512 RGB16 image (and an RGBA16 one with a semi-transparent alpha) is opened in the worker. Each case starts
# from the opened state, edits it, and exports a 16-bit PNG and a PSD. The PNG is decoded by the zlib and numpy code
# below and the PSD by psd-tools, so neither read uses the worker's own decoders. Every sample outside the write mask
# must be bit-equal to the source; samples inside follow the Normal "over" rule (Delete: alpha times 1 - coverage) in
# 16 bits, +-1 (+-2 for the PNG composite of the semi-transparent image, whose fully transparent pixels are black). Undo, redo and a recovery in a fresh worker on the same journal are
# exported and checked again. Run it with the Python that has numpy and psd-tools (docs/native.md 12).
import argparse
import hashlib
import io
import json
import struct
import subprocess
import sys
import tempfile
import zlib

import numpy as np
from psd_tools import PSDImage
from psd_tools.compression import decompress
from psd_tools.constants import Compression

MAGIC = 0x31465044
CHUNK = 8 << 20
SIDE = 512


class Worker:
    def __init__(self, path, data_dir):
        self.proc = subprocess.Popen([path, '--data-dir', data_dir], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)
        self.seq = 0

    def call(self, method, payload, binary=b''):
        self.seq += 1
        body = json.dumps({'protocol_version': '1.0', 'request_id': f'd{self.seq}', 'method': method, 'payload': payload}).encode()
        self.proc.stdin.write(struct.pack('<III', MAGIC, len(body), len(binary)) + body + binary)
        self.proc.stdin.flush()
        magic, jlen, blen = struct.unpack('<III', self.proc.stdout.read(12))
        assert magic == MAGIC
        reply = json.loads(self.proc.stdout.read(jlen))
        data = self.proc.stdout.read(blen) if blen else b''
        if not reply.get('ok'):
            raise RuntimeError(f'{method}: {reply.get("error")}')
        return reply['result'], data

    def open(self, data):
        asset = self.call('asset.begin', {'name': 'deep.png', 'size': len(data), 'chunk_bytes': CHUNK})[0]['asset_id']
        for at in range(0, len(data), CHUNK):
            part = data[at:at + CHUNK]
            self.call('asset.chunk', {'asset_id': asset, 'offset': at, 'sha256': hashlib.sha256(part).hexdigest()}, part)
        self.call('asset.commit', {'asset_id': asset})
        try:
            return self.call('document.open', {'asset_id': asset})[0]
        finally:
            self.call('asset.release', {'asset_id': asset})

    def export(self, doc, fmt):
        out = self.call('document.export', {'document_id': doc, 'format': fmt, 'convert_srgb': False})[0]
        blob = b''
        while len(blob) < out['size']:
            blob += self.call('asset.read', {'asset_id': out['asset_id'], 'offset': len(blob), 'length': CHUNK})[1]
        self.call('asset.release', {'asset_id': out['asset_id']})
        return blob, out.get('export_report')

    def close(self):
        self.proc.stdin.close()
        self.proc.wait()


def source(alpha):
    y, x = np.mgrid[0:SIDE, 0:SIDE]
    img = np.zeros((SIDE, SIDE, 4), np.uint16)
    img[..., 0] = 0x4000 | ((x * 7 + y * 13) & 255)
    img[..., 1] = 0x8073
    img[..., 2] = 0xC000 | ((x * 3 + y * 5 + 0xB9) & 255)
    img[..., 3] = (0x8000 | ((x + y * 3) & 255)) if alpha else 0xFFFF
    return img


def chunk(tag, data):
    return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))


def encode_png(img, alpha):
    channels = 4 if alpha else 3
    rows = img[..., :channels].astype('>u2').reshape(SIDE, -1).view(np.uint8)
    raw = np.concatenate([np.zeros((SIDE, 1), np.uint8), rows], axis=1).tobytes()
    head = struct.pack('>IIBBBBB', SIDE, SIDE, 16, 6 if alpha else 2, 0, 0, 0)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', head) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')


def paeth_row(row, prev, bpp):
    out, prev = bytearray(row.tobytes()), prev.tobytes()
    for i in range(len(out)):
        a = out[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        p = a + b - c
        pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
        out[i] = (out[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
    return np.frombuffer(bytes(out), np.uint8)


def average_row(row, prev, bpp):
    out, prev = bytearray(row.tobytes()), prev.tobytes()
    for i in range(len(out)):
        a = out[i - bpp] if i >= bpp else 0
        out[i] = (out[i] + ((a + prev[i]) >> 1)) & 255
    return np.frombuffer(bytes(out), np.uint8)


def decode_png16(blob):
    assert blob[:8] == b'\x89PNG\r\n\x1a\n'
    at, idat, head = 8, [], None
    while at < len(blob):
        size, tag = struct.unpack_from('>I4s', blob, at)
        body = blob[at + 8:at + 8 + size]
        if tag == b'IHDR':
            head = struct.unpack('>IIBBBBB', body)
        elif tag == b'IDAT':
            idat.append(body)
        at += 12 + size
    w, h, depth, color, _, _, interlace = head
    if depth != 16 or color not in (2, 6) or interlace != 0:
        raise ValueError(f'expected a non-interlaced 16-bit RGB or RGBA PNG, got depth {depth} colour type {color}')
    channels = 4 if color == 6 else 3
    bpp = channels * 2
    lines = np.frombuffer(zlib.decompress(b''.join(idat)), np.uint8).reshape(h, 1 + w * bpp)
    prev = np.zeros(w * bpp, np.uint8)
    rows = np.empty((h, w * bpp), np.uint8)
    for y in range(h):
        kind, row = int(lines[y, 0]), lines[y, 1:]
        if kind == 0:
            cur = row.copy()
        elif kind == 1:
            cur = np.cumsum(row.reshape(w, bpp), axis=0, dtype=np.uint8).reshape(-1)
        elif kind == 2:
            cur = row + prev
        elif kind == 3:
            cur = average_row(row, prev, bpp)
        elif kind == 4:
            cur = paeth_row(row, prev, bpp)
        else:
            raise ValueError(f'PNG filter {kind}')
        rows[y] = cur
        prev = cur
    samples = rows.view('>u2').reshape(h, w, channels).astype(np.uint16)
    if channels == 3:
        samples = np.concatenate([samples, np.full((h, w, 1), 0xFFFF, np.uint16)], axis=2)
    return samples


def psd_layer16(blob):
    psd = PSDImage.open(io.BytesIO(blob))
    if psd.depth != 16:
        raise ValueError(f'PSD depth {psd.depth}')
    layers = [l for l in psd.descendants() if l.kind not in ('group', 'adjustment')]
    out = np.zeros((SIDE, SIDE, 4), np.uint16)
    layer = layers[0]
    rec = layer._record
    left, top, right, bottom = rec.left, rec.top, rec.right, rec.bottom
    w, h = right - left, bottom - top
    for info, data in zip(rec.channel_info, layer._channels):
        if info.id not in (-1, 0, 1, 2) or w <= 0 or h <= 0:
            continue
        raw = decompress(data.data, Compression(data.compression), w, h, 16, psd.version)
        plane = np.frombuffer(raw, '>u2').reshape(h, w)
        x0, y0 = max(0, left), max(0, top)
        x1, y1 = min(SIDE, right), min(SIDE, bottom)
        out[y0:y1, x0:x1, 3 if info.id == -1 else info.id] = plane[y0 - top:y1 - top, x0 - left:x1 - left]
    if not any(i.id == -1 for i in rec.channel_info):
        out[..., 3] = 0xFFFF
    return out


def over(before, color, cover):
    k = cover.astype(np.float64)[..., None] / 255.0
    a_s = color[3] / 255.0 * k
    a_b = before[..., 3:4] / 65535.0
    a_o = a_s + a_b * (1.0 - a_s)
    cs = np.array(color[:3], np.float64) / 255.0
    cb = before[..., :3] / 65535.0
    with np.errstate(invalid='ignore', divide='ignore'):
        rgb = np.where(a_o > 0, (cs * a_s + cb * a_b * (1.0 - a_s)) / a_o, 0.0)
    return np.rint(np.concatenate([rgb, a_o], axis=2) * 65535.0).astype(np.int64)


def cleared(before, cover, composite):
    k = cover.astype(np.float64) / 255.0
    out = before.astype(np.int64).copy()
    out[..., 3] = np.rint(before[..., 3] * (1.0 - k)).astype(np.int64)
    if composite:
        out[out[..., 3] == 0, :3] = 0
    return out


CASES = [
    {'name': 'rename only (control)', 'ops': lambda l: [{'op': 'layer.rename', 'target_id': l, 'args': {'name': 'renamed'}}]},
    {'name': 'one pixel inside a tile', 'rect': (100, 100, 1, 1), 'color': [200, 200, 200, 255]},
    {'name': '2 x 2 across four tiles', 'rect': (255, 255, 2, 2), 'color': [200, 200, 200, 255]},
    {'name': 'same high bytes, other low bytes', 'rect': (100, 100, 1, 1), 'color': [0x40, 0x80, 0xC0, 255]},
    {'name': 'semi-transparent colour', 'rect': (240, 240, 40, 40), 'color': [200, 30, 90, 128]},
    {'name': 'feathered ellipse', 'ellipse': (200, 180, 150, 120), 'color': [10, 220, 60, 255]},
    {'name': 'feathered ellipse, delete', 'ellipse': (230, 230, 60, 70), 'clear': True},
    {'name': 'add noise in a rectangle (8-bit operator)', 'box': (120, 200, 200, 100), 'noise': True},
]


def selection_of(worker, doc, case):
    if 'ellipse' in case or 'box' in case:
        x, y, w, h = case.get('ellipse') or case['box']
        kind = 'ellipse' if 'ellipse' in case else 'rect'
        return [{'op': 'selection.set', 'args': {'mode': 'replace', 'shape': {'kind': kind, 'x': x, 'y': y, 'w': w, 'h': h},
                                                  'antialias': kind == 'ellipse', 'feather': 10 if kind == 'ellipse' else 0}}]
    return []


def edit_ops(case, layer):
    if 'ops' in case:
        return case['ops'](layer)
    if case.get('noise'):
        return [{'op': 'filter.apply', 'target_id': layer, 'args': {'kind': 'add_noise', 'amount': 0.2, 'distribution': 'uniform',
                                                                     'monochromatic': False, 'seed': 3}}]
    if case.get('clear'):
        return [{'op': 'pixels.clear', 'target_id': layer, 'args': {}}]
    args = {'color': case['color']}
    if 'rect' in case:
        x, y, w, h = case['rect']
        args['rect'] = {'x': x, 'y': y, 'w': w, 'h': h}
    return [{'op': 'fill.apply', 'target_id': layer, 'args': args}]


def cover_of(worker, doc, case):
    cover = np.zeros((SIDE, SIDE), np.uint8)
    if 'ops' in case:
        return cover
    if 'rect' in case:
        x, y, w, h = case['rect']
        cover[y:y + h, x:x + w] = 255
        return cover
    result, data = worker.call('selection.read', {'document_id': doc, 'rect': {'x': 0, 'y': 0, 'w': SIDE, 'h': SIDE}})
    r = result['rect']
    cover[r['y']:r['y'] + r['h'], r['x']:r['x'] + r['w']] = np.frombuffer(data, np.uint8).reshape(r['h'], r['w'])
    return cover


def expected(case, before, cover, composite):
    if 'ops' in case or case.get('noise'):
        return None
    if case.get('clear'):
        return cleared(before, cover, composite)
    return over(before, case['color'], cover)


def tally(before, after, cover, want, tol):
    mask = np.repeat((cover > 0)[..., None], 4, axis=2)
    outside = int((before[~mask] != after[~mask]).sum())
    inside = int(mask.sum())
    off = 0 if want is None else int((np.abs(want[mask] - after[mask].astype(np.int64)) > tol).sum())
    return {'outside_samples': int((~mask).sum()), 'outside_changed': outside, 'inside_samples': inside, 'inside_off_rule': off}


def read_both(worker, doc):
    png, report = worker.export(doc, 'png')
    psd, _ = worker.export(doc, 'psd')
    return decode_png16(png), psd_layer16(psd), report


def run_image(path, alpha):
    img = source(alpha)
    rows = []
    failures = 0
    for case in CASES:
        data_dir = tempfile.mkdtemp(prefix='deep-check-')
        worker = Worker(path, data_dir)
        opened = worker.open(encode_png(img, alpha))
        doc, layer, rev = opened['document_id'], opened['nodes'][0]['id'], opened['revision']
        assert opened.get('bit_depth') == 16, opened.get('bit_depth')

        def commit(ops):
            nonlocal rev
            tx = {'transaction_id': f't{rev}', 'expected_revision': rev, 'origin': 'human',
                  'policy': {'scopes': ['document:write']}, 'operations': ops}
            rev = worker.call('edit.commit', {'document_id': doc, 'transaction': tx})[0]['revision']

        def history(method):
            nonlocal rev
            rev = worker.call(method, {'document_id': doc, 'expected_revision': rev})[0]['revision']

        sel = selection_of(worker, doc, case)
        if sel:
            commit(sel)
        png0, psd0, _ = read_both(worker, doc)
        if not np.array_equal(psd0, img):
            raise SystemExit(f'{case["name"]}: the PSD of the opened image does not match the source')
        cover = cover_of(worker, doc, case)
        commit(edit_ops(case, layer))
        png1, psd1, report = read_both(worker, doc)
        row = {'image': 'RGBA16, semi-transparent' if alpha else 'RGB16', 'case': case['name'],
               'png_depth': 16, 'png_report': report,
               'psd': tally(psd0, psd1, cover, expected(case, psd0, cover, False), 1),
               'png': tally(png0, png1, cover, expected(case, png0, cover, True), 2 if alpha else 1)}
        history('edit.undo')
        u_png, u_psd, _ = read_both(worker, doc)
        history('edit.redo')
        r_png, r_psd, _ = read_both(worker, doc)
        row['undo_exact'] = bool(np.array_equal(u_png, png0) and np.array_equal(u_psd, psd0))
        row['redo_exact'] = bool(np.array_equal(r_png, png1) and np.array_equal(r_psd, psd1))
        journal = doc
        worker.proc.kill()
        worker.proc.wait()
        second = Worker(path, data_dir)
        recovered = second.call('document.recover', {'journal_id': journal})[0]['document_id']
        v_png, v_psd, _ = read_both(second, recovered)
        row['recovery_exact'] = bool(np.array_equal(v_png, png1) and np.array_equal(v_psd, psd1))
        second.close()
        bad = (row['psd']['outside_changed'] or row['png']['outside_changed'] or row['psd']['inside_off_rule'] or
               row['png']['inside_off_rule'] or not row['undo_exact'] or not row['redo_exact'] or not row['recovery_exact'])
        failures += 1 if bad else 0
        rows.append(row)
        print(f"{'FAIL' if bad else ' ok '} {row['image']:<26} {case['name']:<44} outside changed psd {row['psd']['outside_changed']:>7} "
              f"png {row['png']['outside_changed']:>7}; inside off psd {row['psd']['inside_off_rule']:>5} png {row['png']['inside_off_rule']:>5}; "
              f"undo {row['undo_exact']} redo {row['redo_exact']} recovery {row['recovery_exact']}")
    return rows, failures


def main():
    parser = argparse.ArgumentParser(description='16-bit write-mask check on exported PNG and PSD files')
    parser.add_argument('worker')
    parser.add_argument('--json')
    args = parser.parse_args()
    rows, failures = [], 0
    for alpha in (False, True):
        r, f = run_image(args.worker, alpha)
        rows += r
        failures += f
    if args.json:
        with open(args.json, 'w') as out:
            json.dump(rows, out, indent=2)
    print(f'deep-check: {len(rows)} cases, {failures} failed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
