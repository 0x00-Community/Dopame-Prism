#!/usr/bin/env python3
# Cross-checks the worker's PSD import/export against psd-tools (an independent decoder).
#   psd-check.py <editor-worker> import <file.psd>...     worker layers vs psd-tools layers
#   psd-check.py <editor-worker> roundtrip <file.psd>...  also export PSD from the worker and read it back with psd-tools
import hashlib
import json
import struct
import subprocess
import sys
import tempfile

import numpy as np
from psd_tools import PSDImage

MAGIC = 0x31465044
CHUNK = 8 << 20
BLEND = {'NORMAL': 'normal', 'MULTIPLY': 'multiply', 'SCREEN': 'screen', 'OVERLAY': 'overlay', 'DARKEN': 'darken',
         'LIGHTEN': 'lighten', 'COLOR_DODGE': 'color-dodge', 'COLOR_BURN': 'color-burn', 'HARD_LIGHT': 'hard-light',
         'SOFT_LIGHT': 'soft-light', 'DIFFERENCE': 'difference', 'EXCLUSION': 'exclusion', 'LINEAR_DODGE': 'linear-dodge'}


class Worker:
    def __init__(self, path):
        self.proc = subprocess.Popen([path, '--data-dir', tempfile.mkdtemp(prefix='psd-check-')], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.seq = 0

    def call(self, method, payload, binary=b''):
        self.seq += 1
        body = json.dumps({'protocol_version': '1.0', 'request_id': f'c{self.seq}', 'method': method, 'payload': payload}).encode()
        self.proc.stdin.write(struct.pack('<III', MAGIC, len(body), len(binary)) + body + binary)
        self.proc.stdin.flush()
        magic, jlen, blen = struct.unpack('<III', self.proc.stdout.read(12))
        assert magic == MAGIC
        reply = json.loads(self.proc.stdout.read(jlen))
        data = self.proc.stdout.read(blen) if blen else b''
        if not reply.get('ok'):
            raise RuntimeError(f'{method}: {reply.get("error")}')
        return reply['result'], data

    def upload(self, data, name):
        asset = self.call('asset.begin', {'name': name, 'size': len(data), 'chunk_bytes': CHUNK})[0]['asset_id']
        for at in range(0, len(data), CHUNK):
            part = data[at:at + CHUNK]
            self.call('asset.chunk', {'asset_id': asset, 'offset': at, 'sha256': hashlib.sha256(part).hexdigest()}, part)
        self.call('asset.commit', {'asset_id': asset})
        return asset

    def download(self, asset, size):
        out = bytearray()
        for at in range(0, size, 16 << 20):
            out += self.call('asset.read', {'asset_id': asset, 'offset': at, 'length': 16 << 20})[1]
        return bytes(out)

    def pixels(self, doc, layer, rect):
        if rect[2] <= 0 or rect[3] <= 0:
            return np.zeros((0, 0, 4), np.uint8)
        payload = {'document_id': doc, 'rect': {'x': rect[0], 'y': rect[1], 'w': rect[2], 'h': rect[3]}}
        method = 'composite.read'
        if layer:
            payload['layer_id'] = layer
            method = 'layer.read'
        result, data = self.call(method, payload)
        r = result['rect']
        return np.frombuffer(data, np.uint8).reshape(r['h'], r['w'], 4)


def matte(rgba):
    a = rgba[..., 3:4].astype(int)
    rgb = (rgba[..., :3].astype(int) * a + 255 * (255 - a) + 127) // 255
    return np.concatenate([rgb, a], axis=2)


def pixel_layers(psd):
    return [l for l in psd.descendants() if l.kind != 'group' and not (l.kind == 'adjustment')]


def clip_box(layer, w, h):
    x0, y0, x1, y1 = layer.bbox
    x0, y0, x1, y1 = max(0, x0), max(0, y0), min(w, x1), min(h, y1)
    return (x0, y0, max(0, x1 - x0), max(0, y1 - y0))


def reference(layer, box):
    image = layer.topil()
    if image is None or box[2] == 0 or box[3] == 0:
        return None
    arr = np.array(image.convert('RGBA'))
    ox, oy = box[0] - layer.bbox[0], box[1] - layer.bbox[1]
    return arr[oy:oy + box[3], ox:ox + box[2]]


def parent_name(layer):
    p = layer.parent
    return p.name if p is not None and getattr(p, 'kind', None) == 'group' else None


def compare_layers(w, psd, doc, all_nodes, label):
    layers = pixel_layers(psd)
    names = {n['id']: n['name'] for n in all_nodes}
    nodes = [n for n in all_nodes if n.get('kind') != 'group']
    groups = [n for n in all_nodes if n.get('kind') == 'group']
    problems = []
    ref_groups = [l for l in psd.descendants() if l.kind == 'group']
    if len(groups) != len(ref_groups):
        problems.append(f'{label}: {len(groups)} worker groups vs {len(ref_groups)} psd-tools groups')
    if len(layers) != len(nodes):
        return [f'{label}: {len(nodes)} worker layers vs {len(layers)} psd-tools layers']
    worst = 0
    for ref, node in zip(layers, nodes):
        if ref.name != node['name']:
            problems.append(f'{label}: name {node["name"]!r} vs {ref.name!r}')
        if ref.visible != node['visible']:
            problems.append(f'{label}: {ref.name!r} visible {node["visible"]} vs {ref.visible}')
        mine = names.get(node.get('parent_id')) if node.get('parent_id') else None
        if mine != parent_name(ref):
            problems.append(f'{label}: {ref.name!r} parent {mine!r} vs {parent_name(ref)!r}')
        box = clip_box(ref, psd.width, psd.height)
        expected = reference(ref, box)
        if expected is None:
            continue
        got = w.pixels(doc, node['id'], box)
        if got.shape != expected.shape:
            problems.append(f'{label}: {ref.name!r} shape {got.shape} vs {expected.shape}')
            continue
        diff = np.abs(got.astype(int) - expected.astype(int))
        visible = expected[..., 3] > 0
        colour = diff[..., :3][visible].max() if visible.any() else 0
        alpha = diff[..., 3].max() if diff.size else 0
        worst = max(worst, int(colour), int(alpha))
    if worst > 0:
        problems.append(f'{label}: max pixel difference {worst}')
    return problems


def main():
    worker_path, mode, files = sys.argv[1], sys.argv[2], sys.argv[3:]
    w = Worker(worker_path)
    failed = 0
    for path in files:
        name = path.split('/')[-1]
        data = open(path, 'rb').read()
        psd = PSDImage.open(path)
        source = w.upload(data, name)
        opened, _ = w.call('document.open', {'asset_id': source})
        w.call('asset.release', {'asset_id': source})
        doc, nodes = opened['document_id'], opened['nodes']
        report = opened.get('import_report', {})
        problems = compare_layers(w, psd, doc, nodes, 'import')
        all_nodes = nodes
        if mode == 'roundtrip':
            exported, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
            blob = w.download(exported['asset_id'], exported['size'])
            out = tempfile.NamedTemporaryFile(suffix='.psd', delete=False)
            out.write(blob)
            out.close()
            again = PSDImage.open(out.name)
            layers = pixel_layers(again)
            nodes = [n for n in nodes if n.get('kind') != 'group']
            if len(layers) != len(nodes):
                problems.append(f'export: {len(layers)} layers vs {len(nodes)}')
            for ref, node in zip(layers, nodes):
                blend = BLEND.get(str(ref.blend_mode).split('.')[-1], '?')
                if blend != node['blend_mode']:
                    problems.append(f'export: {ref.name!r} blend {blend} vs {node["blend_mode"]}')
                if abs(ref.opacity / 255 - node['opacity']) > 0.5 / 255:
                    problems.append(f'export: {ref.name!r} opacity {ref.opacity} vs {node["opacity"]}')
                if ref.visible != node['visible']:
                    problems.append(f'export: {ref.name!r} visible {ref.visible} vs {node["visible"]}')
            problems += compare_layers(w, again, doc, all_nodes, 'export')
            merged = matte(np.array(again.topil().convert('RGBA')))
            composite = matte(w.pixels(doc, None, (0, 0, again.width, again.height)))
            diff = int(np.abs(merged - composite).max())
            if diff > 1:
                problems.append(f'export: merged image differs from the worker composite by {diff} (matted against white)')
            w.call('asset.release', {'asset_id': exported['asset_id']})
        w.call('document.close', {'document_id': doc})
        status = 'OK  ' if not problems else 'FAIL'
        failed += bool(problems)
        degraded = len(report.get('degraded', []))
        lost = len(report.get('lost', []))
        print(f'{status} {name}: {len(nodes)} layers, report degraded {degraded} lost {lost}')
        for p in problems:
            print(f'     {p}')
    w.proc.stdin.close()
    w.proc.wait()
    print(f'{len(files) - failed}/{len(files)} passed')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
