#!/usr/bin/env python3
# Cross-checks the worker's PSD import/export against psd-tools (an independent decoder).
#   psd-check.py <editor-worker> import <file.psd>...     worker layers vs psd-tools layers
#   psd-check.py <editor-worker> roundtrip <file.psd>...  also export PSD from the worker and read it back with psd-tools
#   psd-check.py <editor-worker> layers                   adjustment and fill layers made in the worker, read by psd-tools
import hashlib
import json
import struct
import subprocess
import sys
import tempfile

import numpy as np
from attr import astuple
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


SELECTIVE = [[(-40 + 3 * (r * 4 + k)) if (-40 + 3 * (r * 4 + k)) <= 40 else 0 for k in range(4)] for r in range(9)]
LAYER_CASES = [
    ('levels', {'in_black': 12, 'in_white': 230, 'gamma': 1.35, 'out_black': 5, 'out_white': 250},
     lambda l: (tuple(astuple(l.master))[:5], (12, 230, 5, 250, 135))),
    ('curves', {'points': [[0, 10], [64, 40], [128, 160], [200, 230], [255, 250]]},
     lambda l: ([tuple(p) for p in l.data.data[0]], [(10, 0), (40, 64), (160, 128), (230, 200), (250, 255)])),
    ('brightness_contrast', {'brightness': -37, 'contrast': 64},
     lambda l: ((l.brightness, l.contrast, l.use_legacy), (-37, 64, False))),
    ('hue_saturation', {'hue': -120, 'saturation': 35, 'lightness': -20},
     lambda l: ((tuple(l.master), l.enable_colorization), ((-120, 35, -20), 0))),
    ('color_balance', {'shadow_r': 10, 'shadow_g': -20, 'shadow_b': 30, 'mid_r': -40, 'mid_g': 50, 'mid_b': -60,
                       'high_r': 70, 'high_g': -80, 'high_b': 90, 'preserve': 0},
     lambda l: ((tuple(l.shadows), tuple(l.midtones), tuple(l.highlights), l.luminosity),
                ((10, -20, 30), (-40, 50, -60), (70, -80, 90), 0))),
    ('vibrance', {'vibrance': 45, 'saturation': -15}, lambda l: ((l.vibrance, l.saturation), (45, -15))),
    ('exposure', {'exposure': 1.25, 'offset': -0.05, 'gamma': 0.8},
     lambda l: ((round(l.exposure, 4), round(l.exposure_offset, 4), round(l.gamma, 4)), (1.25, -0.05, 0.8))),
    ('channel_mixer', {'red_r': 80, 'red_g': 20, 'red_b': 0, 'red_c': 5, 'monochrome': 0},
     lambda l: ((l.monochrome, list(l.data)[:5]), (0, [80, 20, 0, 0, 5]))),
    ('selective_color', dict({'relative': 0}, **{f'{r}_{k}': SELECTIVE[i][j] for i, r in enumerate(
        ['reds', 'yellows', 'greens', 'cyans', 'blues', 'magentas', 'whites', 'neutrals', 'blacks'])
        for j, k in enumerate('cmyk')}),
     lambda l: ((l.method, [list(p) for p in l.data[1:]]), (1, SELECTIVE))),
    ('threshold', {'level': 77}, lambda l: (l.threshold, 77)),
    ('posterize', {'levels': 6}, lambda l: (l.posterize, 6)),
    ('invert', {}, lambda l: (l.kind, 'invert')),
    ('photo_filter', {'filter_r': 10, 'filter_g': 120, 'filter_b': 240, 'density': 60, 'preserve': 0},
     lambda l: ((l.color_space, tuple(l.color_components)[:3], l.density, l.luminosity), (0, (2570, 30840, 61680), 60, 0))),
    ('black_white', {'reds': 10, 'yellows': 90, 'greens': -30, 'cyans': 150, 'blues': 0, 'magentas': 250},
     lambda l: ((l.red, l.yellow, l.green, l.cyan, l.blue, l.magenta), (10, 90, -30, 150, 0, 250))),
    ('gradient_map', {'from_r': 20, 'from_g': 0, 'from_b': 90, 'to_r': 250, 'to_g': 220, 'to_b': 10},
     lambda l: ([(s.location, tuple(s.color)[:3]) for s in l.color_stops], [(0, (5140, 0, 23130)), (4096, (64250, 56540, 2570))])),
]


STYLE = {
    'drop_shadow': {'color': [10, 20, 30], 'opacity': 0.6, 'mode': 'multiply', 'angle': 135, 'distance': 7, 'spread': 10, 'size': 9},
    'inner_shadow': {'color': [40, 0, 80], 'opacity': 0.5, 'angle': 45, 'distance': 3, 'choke': 20, 'size': 4},
    'outer_glow': {'color': [255, 240, 0], 'opacity': 0.8, 'mode': 'screen', 'spread': 15, 'size': 6},
    'inner_glow': {'color': [0, 255, 200], 'opacity': 0.4, 'source': 'center', 'choke': 5, 'size': 8},
    'bevel_emboss': {'style': 'pillow_emboss', 'depth': 250, 'direction': 'down', 'size': 6, 'soften': 2, 'angle': 60, 'altitude': 40},
    'satin': {'color': [90, 0, 0], 'opacity': 0.3, 'angle': 30, 'distance': 5, 'size': 7, 'invert': False},
    'stroke': {'size': 3, 'position': 'center', 'color': [0, 0, 255], 'opacity': 0.9},
    'color_overlay': {'color': [0, 128, 0], 'opacity': 0.25, 'mode': 'overlay'},
    'gradient_overlay': {'from': [255, 0, 0], 'to': [0, 0, 255], 'opacity': 0.5, 'style': 'radial', 'angle': 20, 'scale': 70, 'reverse': True},
}


def rgb(d):
    return tuple(int(d[k]) for k in (b'Rd  ', b'Grn ', b'Bl  '))


def code(v):
    return v.decode() if isinstance(v, bytes) else str(v).split('.')[-1]


def mode(e):
    return code(e.blend_mode)


STYLE_CHECKS = [
    ('DropShadow', lambda e: ((rgb(e.color), e.opacity, mode(e), e.angle, e.distance, e.choke, e.size),
                              ((10, 20, 30), 60.0, 'Mltp', 135.0, 7.0, 10.0, 9.0))),
    ('InnerShadow', lambda e: ((rgb(e.color), e.opacity, e.angle, e.distance, e.choke, e.size),
                               ((40, 0, 80), 50.0, 45.0, 3.0, 20.0, 4.0))),
    ('OuterGlow', lambda e: ((rgb(e.color), e.opacity, mode(e), e.choke, e.size), ((255, 240, 0), 80.0, 'Scrn', 15.0, 6.0))),
    ('InnerGlow', lambda e: ((rgb(e.color), e.opacity, code(e.glow_source), e.choke, e.size),
                             ((0, 255, 200), 40.0, 'SrcC', 5.0, 8.0))),
    ('BevelEmboss', lambda e: ((code(e.bevel_style), e.depth, code(e.direction), e.size, e.angle, e.altitude),
                               ('PlEb', 250.0, 'Out ', 6.0, 60.0, 40.0))),
    ('Satin', lambda e: ((rgb(e.color), e.opacity), ((90, 0, 0), 30.0))),
    ('Stroke', lambda e: ((rgb(e.color), e.opacity, e.size, code(e.position)), ((0, 0, 255), 90.0, 3.0, 'CtrF'))),
    ('ColorOverlay', lambda e: ((rgb(e.color), e.opacity, mode(e)), ((0, 128, 0), 25.0, 'Ovrl'))),
    ('GradientOverlay', lambda e: ((e.opacity, e.angle, code(e.type), e.reversed, e.scale), (50.0, 20.0, 'Rdl ', True, 70.0))),
]


def check_layers(w):
    import math
    d, _ = w.call('document.create', {'width': 32, 'height': 24})
    doc = d['document_id']
    rev = 0

    def commit(ops):
        nonlocal rev
        tx = {'schema_version': '1.0', 'transaction_id': f't{rev}', 'document_id': doc, 'expected_revision': rev,
              'origin': 'human', 'label': 'psd-check', 'operations': ops,
              'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}}
        w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev += 1

    for kind, args, _ in LAYER_CASES:
        a = dict(args, kind=kind)
        if kind == 'curves':
            a['lut'] = list(range(256))
        commit([{'op': 'adjustment.create', 'args': dict(a, name=kind)}])
    commit([{'op': 'fill_layer.create', 'args': {'name': 'solid', 'fill': {'kind': 'solid', 'color': [12, 200, 99]}}}])
    commit([{'op': 'fill_layer.create', 'args': {'name': 'gradient', 'fill': {
        'kind': 'gradient', 'from': [255, 0, 0], 'to': [0, 0, 255], 'style': 'radial', 'angle': 30, 'scale': 80}}}])
    commit([{'op': 'layer.create', 'args': {'name': 'styled'}}])
    styled = None
    for node in w.call('document.snapshot', {'document_id': doc})[0]['nodes']:
        if node['name'] == 'styled':
            styled = node['id']
    commit([{'op': 'fill.apply', 'target_id': styled, 'args': {'color': [200, 120, 40, 255], 'rect': {'x': 8, 'y': 6, 'w': 16, 'h': 12}}}])
    commit([{'op': 'layer.style.set', 'target_id': styled, 'args': {'style': STYLE}}])
    exported, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
    out = tempfile.NamedTemporaryFile(suffix='.psd', delete=False)
    out.write(w.download(exported['asset_id'], exported['size']))
    out.close()
    psd = PSDImage.open(out.name)
    by_name = {l.name: l for l in psd}
    problems = []
    for kind, _, check in LAYER_CASES:
        layer = by_name.get(kind)
        if layer is None or layer.kind == 'pixel':
            problems.append(f'{kind}: psd-tools sees {layer.kind if layer else "nothing"}')
            continue
        got, want = check(layer)
        status = 'OK  ' if got == want else 'FAIL'
        if got != want:
            problems.append(f'{kind}: {got} != {want}')
        print(f'{status} {kind:20} psd-tools {type(layer).__name__}: {got}')
    solid = by_name['solid']
    color = {k.decode().strip(): v for k, v in solid.data.items()} if hasattr(solid, 'data') else {}
    print(f'{"OK  " if solid.kind == "solidcolorfill" and color == {"Rd": 12.0, "Grn": 200.0, "Bl": 99.0} else "FAIL"} solid '
          f'{" " * 15}psd-tools {type(solid).__name__}: {color}')
    if solid.kind != 'solidcolorfill' or color != {'Rd': 12.0, 'Grn': 200.0, 'Bl': 99.0}:
        problems.append(f'solid fill: {solid.kind} {color}')
    grad = by_name['gradient']
    got = (grad.kind, round(grad.angle, 3), grad.gradient_kind)
    print(f'{"OK  " if got == ("gradientfill", 30.0, "Radial") else "FAIL"} gradient {" " * 12}psd-tools {type(grad).__name__}: {got}')
    if got != ('gradientfill', 30.0, 'Radial'):
        problems.append(f'gradient fill: {got}')
    effects = {type(e).__name__: e for e in by_name['styled'].effects}
    for name, check in STYLE_CHECKS:
        e = effects.get(name)
        got, want = check(e) if e is not None else ('missing', 'present')
        status = 'OK  ' if got == want else 'FAIL'
        if got != want:
            problems.append(f'{name}: {got} != {want}')
        print(f'{status} {name:20} psd-tools effect: {got}')
    total = len(LAYER_CASES) + 2 + len(STYLE_CHECKS)
    print(f'{total - len(problems)}/{total} passed')
    return problems


def main():
    worker_path, mode, files = sys.argv[1], sys.argv[2], sys.argv[3:]
    w = Worker(worker_path)
    if mode == 'layers':
        problems = check_layers(w)
        w.proc.stdin.close()
        w.proc.wait()
        sys.exit(1 if problems else 0)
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
