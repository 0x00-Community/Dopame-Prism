#!/usr/bin/env python3
"""Compare the worker's ICC conversion with macOS ColorSync (sips) on a colour grid.

usage: tools/icc-check.py native/build/editor-worker [--keep DIR]

For every RGB profile in /System/Library/ColorSync/Profiles the script embeds the profile
into a 17x17x17 colour grid, lets ColorSync convert it to sRGB (sips --matchTo), opens the
embedded file in the worker with profile_policy=convert and compares the RGB values.  It
also reads the "keep" document back with composite.read to_srgb (the display path).
With LittleCMS installed (lcms2.h + liblcms2) it compares against LittleCMS as well, which
follows the profile data literally; ColorSync treats Apple's video profiles specially.
"""
import argparse
import glob
import os
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from importlib import import_module

Worker = import_module('measure-open').Worker

SRGB = '/System/Library/ColorSync/Profiles/sRGB Profile.icc'
STEPS = [min(255, i * 16) for i in range(17)]


def write_png(path, w, h, rgb):
    raw = b''.join(b'\x00' + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def read_png(path):
    data = open(path, 'rb').read()
    pos = 8
    idat = b''
    while pos < len(data):
        n, t = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if t == b'IHDR':
            w, h, depth, ctype = struct.unpack('>IIBB', body[:10])
        elif t == b'IDAT':
            idat += body
        pos += 12 + n
    chans = {2: 3, 6: 4, 0: 1, 4: 2}[ctype]
    bpp = chans * depth // 8
    stride = w * bpp
    raw = zlib.decompress(idat)
    out = bytearray()
    prev = bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out += line
        prev = line
    rgb = []
    for i in range(w * h):
        px = out[i * bpp:(i + 1) * bpp]
        if depth == 16:
            px = [round(((px[k * 2] << 8) | px[k * 2 + 1]) / 257) for k in range(chans)]
        rgb.append(tuple(px[:3]))
    return w, h, rgb


def stats(a, b):
    diffs = sorted(max(abs(x - y) for x, y in zip(p, q)) for p, q in zip(a, b))
    return diffs[-1], diffs[int(len(diffs) * 0.99)], sum(diffs) / len(diffs)


def build_lcms(tmp):
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lcms-convert.c')
    exe = os.path.join(tmp, 'lcms-convert')
    for prefix in ('/opt/homebrew', '/usr/local', '/usr'):
        if os.path.exists(os.path.join(prefix, 'include', 'lcms2.h')):
            r = subprocess.run(['cc', '-O2', f'-I{prefix}/include', src, f'-L{prefix}/lib', '-llcms2', '-o', exe],
                               capture_output=True)
            if r.returncode == 0:
                return exe
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('worker')
    ap.add_argument('--keep', default='')
    args = ap.parse_args()
    tmp = args.keep or tempfile.mkdtemp(prefix='icc-check-')
    os.makedirs(tmp, exist_ok=True)
    colors = [(r, g, b) for r in STEPS for g in STEPS for b in STEPS]
    w = 71
    h = (len(colors) + w - 1) // w
    colors += [(0, 0, 0)] * (w * h - len(colors))
    grid = os.path.join(tmp, 'grid.png')
    write_png(grid, w, h, bytes(v for c in colors for v in c))
    lcms = build_lcms(tmp)
    grid_rgb = bytes(v for c in colors for v in c)
    worker = Worker(args.worker)
    worker.call('session.handshake', {'client': 'icc-check', 'protocol_versions': ['1.0']})
    print(f'{"profile":34} {"worker":10} {"vs ColorSync max/p99/mean":28} {"vs LittleCMS":22} display path')
    for icc in sorted(glob.glob('/System/Library/ColorSync/Profiles/*.icc')):
        name = os.path.basename(icc)[:-4]
        safe = name.replace(' ', '_').replace('(', '').replace(')', '')
        emb = os.path.join(tmp, f'emb_{safe}.png')
        ref = os.path.join(tmp, f'ref_{safe}.png')
        r1 = subprocess.run(['sips', '--embedProfile', icc, grid, '--out', emb], capture_output=True)
        if r1.returncode != 0:
            print(f'{name:34} sips cannot embed it (not RGB)')
            continue
        subprocess.run(['sips', '--matchTo', SRGB, emb, '--out', ref], capture_output=True, check=True)
        _, _, want = read_png(ref)
        data = open(emb, 'rb').read()
        reply, _ = worker.call('document.open_png', {'name': name, 'profile_policy': 'convert'}, data)
        report = reply['result']['profile_report']
        if report['action'] != 'converted':
            print(f'{name:34} {report["action"]:10} {report.get("reason", "")}')
            continue
        doc = reply['result']['document_id']
        _, px = worker.call('composite.read', {'document_id': doc})
        got = [tuple(px[i * 4:i * 4 + 3]) for i in range(w * h)]
        kept, _ = worker.call('document.open_png', {'name': name, 'profile_policy': 'keep'}, data)
        _, shown = worker.call('composite.read', {'document_id': kept['result']['document_id'], 'to_srgb': True})
        disp = [tuple(shown[i * 4:i * 4 + 3]) for i in range(w * h)]
        m, p99, mean = stats(got, want)
        same = 'identical' if disp == got else 'DIFFERENT'
        other = 'n/a'
        if lcms:
            out = subprocess.run([lcms, icc], input=grid_rgb, capture_output=True, check=True).stdout
            ref2 = [tuple(out[i * 3:i * 3 + 3]) for i in range(w * h)]
            m2, p2, mean2 = stats(got, ref2)
            other = f'{m2:3d} / {p2:3d} / {mean2:5.3f}'
        print(f'{name:34} {"converted":10} {m:3d} / {p99:3d} / {mean:5.3f}{"":13} {other:22} {same}')
    worker.close()


if __name__ == '__main__':
    main()
