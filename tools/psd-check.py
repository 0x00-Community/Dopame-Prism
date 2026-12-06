#!/usr/bin/env python3
# Cross-checks the worker's PSD import/export against psd-tools (an independent decoder).
#   psd-check.py <editor-worker> import <file.psd>...     worker layers vs psd-tools layers
#   psd-check.py <editor-worker> roundtrip <file.psd>...  also export PSD from the worker and read it back with psd-tools
#   psd-check.py <editor-worker> roundtrip-psb <file.psd>...  the same with a PSB (Large Document Format) export
#   psd-check.py <editor-worker> layers                   adjustment and fill layers made in the worker, read by psd-tools
#   psd-check.py <editor-worker> text [<file.psd>...]     type layers made, opened, edited and saved by the worker, read by psd-tools
#   psd-check.py <editor-worker> text-path [<file.psd>...] type on a path and in a shape saved by the worker, its Txt2 frames read by psd-tools
#   psd-check.py <editor-worker> artboards [<file.psd>...] artboards made (or opened) and saved by the worker, read by psd-tools
#   psd-check.py <editor-worker> smart-filters [<file.psd>...] smart filters, their blending and filter masks saved by the worker, read by psd-tools
#   psd-check.py <editor-worker> identity <placedLayer.psd>  a linked smart object's type, file, UUID, transform, SoLE block and pixels
#                                                           after save, other edits, rasterize, undo, redo, recovery and Replace Contents
import hashlib
import json
import math
import struct
import subprocess
import sys
import tempfile

import numpy as np
from attr import astuple
from psd_tools import PSDImage
from psd_tools.compression import decompress
from psd_tools.constants import Compression, Tag

MAGIC = 0x31465044
CHUNK = 8 << 20
BLEND = {'NORMAL': 'normal', 'MULTIPLY': 'multiply', 'SCREEN': 'screen', 'OVERLAY': 'overlay', 'DARKEN': 'darken',
         'LIGHTEN': 'lighten', 'COLOR_DODGE': 'color-dodge', 'COLOR_BURN': 'color-burn', 'HARD_LIGHT': 'hard-light',
         'SOFT_LIGHT': 'soft-light', 'DIFFERENCE': 'difference', 'EXCLUSION': 'exclusion', 'LINEAR_DODGE': 'linear-dodge'}


class Worker:
    def __init__(self, path, data_dir=None):
        self.path = path
        self.data_dir = data_dir or tempfile.mkdtemp(prefix='psd-check-')
        self.proc = subprocess.Popen([path, '--data-dir', self.data_dir], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.seq = 0

    def stop(self):
        self.proc.stdin.close()
        self.proc.wait()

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
    return [l for l in psd.descendants() if l.kind not in ('group', 'artboard', 'adjustment')]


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
    return p.name if p is not None and getattr(p, 'kind', None) in ('group', 'artboard') else None


def compare_layers(w, psd, doc, all_nodes, label):
    layers = pixel_layers(psd)
    names = {n['id']: n['name'] for n in all_nodes}
    nodes = [n for n in all_nodes if n.get('kind') != 'group']
    groups = [n for n in all_nodes if n.get('kind') == 'group']
    problems = []
    ref_groups = [l for l in psd.descendants() if l.kind in ('group', 'artboard')]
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
    'outer_glow': {'color': [255, 240, 0], 'opacity': 0.8, 'mode': 'screen', 'spread': 15, 'size': 6, 'range': 30, 'jitter': 0.25,
                   'fill_type': 'gradient', 'gradient': {'from': [255, 0, 0], 'to': [0, 0, 255], 'to_opacity': 0.5}},
    'inner_glow': {'color': [0, 255, 200], 'opacity': 0.4, 'source': 'center', 'choke': 5, 'size': 8, 'range': 70},
    'bevel_emboss': {'style': 'pillow_emboss', 'technique': 'chisel_hard', 'depth': 250, 'direction': 'down', 'size': 6, 'soften': 2,
                     'angle': 60, 'altitude': 40},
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


def glow_gradient(e):
    g = e.gradient
    if g is None:
        return None
    colors = [rgb(c[b'Clr ']) for c in g[b'Clrs']]
    opacity = [float(t[b'Opct'].value) for t in g[b'Trns']]
    return (colors[0], colors[-1], opacity[0], opacity[-1])


STYLE_CHECKS = [
    ('DropShadow', lambda e: ((rgb(e.color), e.opacity, mode(e), e.angle, e.distance, e.choke, e.size),
                              ((10, 20, 30), 60.0, 'Mltp', 135.0, 7.0, 10.0, 9.0))),
    ('InnerShadow', lambda e: ((rgb(e.color), e.opacity, e.angle, e.distance, e.choke, e.size),
                               ((40, 0, 80), 50.0, 45.0, 3.0, 20.0, 4.0))),
    ('OuterGlow', lambda e: ((rgb(e.color), e.opacity, mode(e), e.choke, e.size, e.quality_range, e.quality_jitter, glow_gradient(e)),
                             ((255, 240, 0), 80.0, 'Scrn', 15.0, 6.0, 30.0, 25.0, ((255, 0, 0), (0, 0, 255), 100.0, 50.0)))),
    ('InnerGlow', lambda e: ((rgb(e.color), e.opacity, code(e.glow_source), e.choke, e.size, e.quality_range, glow_gradient(e)),
                             ((0, 255, 200), 40.0, 'SrcC', 5.0, 8.0, 70.0, None))),
    ('BevelEmboss', lambda e: ((code(e.bevel_style), code(e.bevel_type), e.depth, code(e.direction), e.size, e.angle, e.altitude),
                               ('PlEb', 'PrBL', 250.0, 'Out ', 6.0, 60.0, 40.0))),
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


def effective_runs(spec):
    base = {'font': spec['font'], 'size': spec['size'], 'color': list(spec['color']), 'tracking': spec.get('tracking', 0)}
    runs = spec.get('runs') or [{'length': len(spec['content'].encode('utf-16-le')) // 2}]
    out = []
    for r in runs:
        run = dict(base, **{k: v for k, v in r.items() if k in ('length', 'font', 'size', 'color', 'tracking')})
        if out and all(out[-1][k] == run[k] for k in ('font', 'size', 'color')):
            out[-1]['length'] += run['length']
        else:
            out.append(run)
    return out


def psd_tools_runs(layer):
    ed, rd = layer.engine_dict, layer.resource_dict
    fonts = [f['Name'] for f in rd['FontSet']]
    normal = dict(rd['StyleSheetSet'][int(rd.get('TheNormalStyleSheet', 0))]['StyleSheetData'])
    normal.update(dict(ed['StyleRun']['DefaultRunData']['StyleSheet']['StyleSheetData']))
    scale = layer.tagged_blocks.get_data(Tag.TYPE_TOOL_OBJECT_SETTING).transform[3]
    out = []
    for r, n in zip(ed['StyleRun']['RunArray'], ed['StyleRun']['RunLengthArray']):
        s = dict(normal)
        s.update(dict(r['StyleSheet']['StyleSheetData']))
        run = {'length': int(n), 'font': fonts[int(s['Font'])], 'size': round(float(s['FontSize']) * scale, 3),
               'color': [round(float(v) * 255) for v in list(s['FillColor']['Values'])[1:]],
               'tracking': int(s.get('Tracking', 0))}
        if out and all(out[-1][k] == run[k] for k in ('font', 'size', 'color')):
            out[-1]['length'] += run['length']
        else:
            out.append(run)
    if out:
        out[-1]['length'] -= 1
    return out


def check_text(w, files):
    rev = {}

    def commit(doc, ops):
        r = rev.get(doc, 0)
        tx = {'schema_version': '1.0', 'transaction_id': f't{doc}{r}', 'document_id': doc, 'expected_revision': r,
              'origin': 'human', 'label': 'psd-check', 'operations': ops,
              'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}}
        result, _ = w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev[doc] = r + 1
        return result

    def saved(doc):
        exported, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
        out = tempfile.NamedTemporaryFile(suffix='.psd', delete=False)
        out.write(w.download(exported['asset_id'], exported['size']))
        out.close()
        w.call('asset.release', {'asset_id': exported['asset_id']})
        return PSDImage.open(out.name), exported.get('export_report', {}), out.name

    def compare(label, psd, nodes):
        problems = []
        by_name = {}
        for l in psd.descendants():
            by_name.setdefault(l.name, []).append(l)
        for node in nodes:
            if node.get('kind') != 'text':
                continue
            b = node.get('bounds', {})
            box = (b.get('x', 0), b.get('y', 0), b.get('x', 0) + b.get('w', 0), b.get('y', 0) + b.get('h', 0))
            same = by_name.get(node['name'], [])
            layer = next((l for l in same if tuple(l.bbox) == box), same[0] if same else None)
            spec = node['text']
            if layer is None or layer.kind != 'type':
                problems.append(f'{label} {node["name"]!r}: psd-tools sees {layer.kind if layer else "nothing"}')
                continue
            text = layer.text.replace('\r', '\n').rstrip('\n')
            got = psd_tools_runs(layer)
            want = effective_runs(spec)
            sizes_ok = len(got) >= 1 and sum(r['length'] for r in got) == sum(r['length'] for r in want)
            colours = [(r['length'], r['color'], round(r['size'], 3)) for r in got]
            wanted = [(r['length'], list(r['color']), round(r['size'], 3)) for r in want]
            ok = text == spec['content'] and sizes_ok and colours == wanted
            print(f'{"OK  " if ok else "FAIL"} {label} {node["name"]!r}: text {text!r}, runs {colours}, fonts {[r["font"] for r in got]}')
            if not ok:
                problems.append(f'{label} {node["name"]!r}: {text!r} {colours} != {spec["content"]!r} {wanted}')
        return problems

    problems = []
    d, _ = w.call('document.create', {'width': 240, 'height': 120})
    doc = d['document_id']
    spec = {'content': 'Mixed runs\nline two', 'font': '"Helvetica"', 'size': 24, 'color': [10, 20, 30], 'x': 12, 'y': 40,
            'align': 'left', 'leading': 30, 'antialias': True, 'aa': 'smooth',
            'runs': [{'length': 5, 'color': [255, 0, 0], 'size': 30}, {'length': 5, 'font': 'bold "Helvetica"'},
                     {'length': 9, 'color': [0, 0, 255], 'underline': True}]}
    made = commit(doc, [{'op': 'text.create', 'args': {'name': 'made', 'text': spec}}])
    psd, report, path = saved(doc)
    problems += compare('made', psd, made['snapshot']['nodes'])
    for path in files:
        data = open(path, 'rb').read()
        source = w.upload(data, path.split('/')[-1])
        opened, _ = w.call('document.open', {'asset_id': source})
        w.call('asset.release', {'asset_id': source})
        doc = opened['document_id']
        nodes = opened['nodes']
        psd, report, _ = saved(doc)
        problems += compare('unchanged', psd, nodes)
        texts = [n for n in nodes if n.get('kind') == 'text' and 'warp' not in n['text']]
        if not texts:
            continue
        node = texts[0]
        spec = dict(node['text'])
        n = len(spec['content'].encode('utf-16-le')) // 2
        first = 1 if n > 1 else n
        runs = [{'length': first, 'color': [0, 128, 255], 'size': round(spec['size'] * 1.5, 3)}]
        if n > first:
            runs.append({'length': n - first})
        spec['runs'] = runs
        edited = commit(doc, [{'op': 'text.update', 'target_id': node['id'], 'args': {'text': spec}}])
        psd, report, out = saved(doc)
        problems += compare('edited', psd, [x for x in edited['snapshot']['nodes'] if x['id'] == node['id']])
        print(f'     saved {out}; report degraded: {report.get("degraded", [])}')
    print(f'{len(problems)} problems')
    return problems


def txt2_tree(psd):
    raw = psd._record.layer_and_mask_information.tagged_blocks.get_data(b'Txt2')

    def norm(o):
        if hasattr(o, 'items'):
            return {str(k).strip("b'"): norm(v) for k, v in o.items()}
        if isinstance(o, (str, bytes, int, float, bool)) or o is None:
            return o
        if hasattr(o, 'value') and not hasattr(o, '__iter__'):
            return o.value
        try:
            return [norm(x) for x in o]
        except TypeError:
            return getattr(o, 'value', o)
    return norm(raw) if raw is not None else None


def check_text_path(w, files):
    rev = {}

    def commit(doc, op):
        r = rev.get(doc, 0)
        tx = {'schema_version': '1.0', 'transaction_id': f'p{doc}{r}', 'document_id': doc, 'expected_revision': r,
              'origin': 'human', 'label': 'psd-check', 'operations': [op],
              'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}}
        result, _ = w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev[doc] = r + 1
        return result

    def saved(doc):
        exported, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
        out = tempfile.NamedTemporaryFile(suffix='.psd', delete=False)
        out.write(w.download(exported['asset_id'], exported['size']))
        out.close()
        w.call('asset.release', {'asset_id': exported['asset_id']})
        return out.name, exported.get('export_report', {})

    def reopen(path):
        source = w.upload(open(path, 'rb').read(), path.split('/')[-1])
        opened, _ = w.call('document.open', {'asset_id': source})
        w.call('asset.release', {'asset_id': source})
        return opened

    def frames_of(psd):
        tree = txt2_tree(psd)
        frames = tree['0']['8']['0']
        objects = tree['1']['1']
        out = {}
        for layer in psd.descendants():
            if layer.kind != 'type':
                continue
            index = layer._record.tagged_blocks.get_data(Tag.TYPE_TOOL_OBJECT_SETTING).text_data.get(b'TextIndex')
            obj = objects[int(index)]
            frame = frames[int(obj['1']['0'][0]['0'])]['0']
            kind = frame.get('2', {}).get('0', 0)
            points = len(frame.get('1', {}).get('0', [])) // 8
            out[layer.name] = (kind, points, obj['0']['0'].rstrip('\r'), layer.text.rstrip('\r'))
        return out

    problems = []
    k = 0.5522847498 * 60
    circle = {'closed': True, 'anchors': [[200, 100, 200, 100 - k, 200, 100 + k], [140, 160, 140 + k, 160, 140 - k, 160],
                                          [80, 100, 80, 100 + k, 80, 100 - k], [140, 40, 140 - k, 40, 140 + k, 40]]}
    wave = {'closed': False, 'anchors': [[10, 150, 10, 150, 60, 90], [140, 150, 90, 210, 190, 90], [270, 150, 220, 210, 270, 150]]}
    star = {'closed': True, 'anchors': [[140 + 60 * math.cos(a), 100 + 60 * math.sin(a)] * 3
                                        for a in [math.pi * (i / 5 - 0.5) for i in range(10)]]}
    for i, a in enumerate(star['anchors']):
        if i % 2:
            r = 25
            ang = math.pi * (i / 5 - 0.5)
            star['anchors'][i] = [140 + r * math.cos(ang), 100 + r * math.sin(ang)] * 3
    base = {'font': '"Helvetica"', 'size': 16, 'color': [10, 20, 30], 'x': 0, 'y': 0, 'align': 'left', 'leading': 20,
            'antialias': True, 'aa': 'smooth'}
    specs = {
        'round': dict(base, content='Text on a circle, all the way round', path={'mode': 'on', 'subpaths': [circle], 'start': 20, 'flip': False}),
        'wave': dict(base, content='Flipped on a wave', align='center',
                     path={'mode': 'on', 'subpaths': [wave], 'start': 10, 'end': 300, 'flip': True}),
        'star': dict(base, content='Words inside a star shape wrap line by line', align='center',
                     path={'mode': 'in', 'subpaths': [star]}),
        'point': dict(base, content='point', x=10, y=20),
    }
    d, _ = w.call('document.create', {'width': 300, 'height': 220})
    doc = d['document_id']
    for name, spec in specs.items():
        commit(doc, {'op': 'text.create', 'args': {'name': name, 'text': spec}})
    path, report = saved(doc)
    psd = PSDImage.open(path)
    frames = frames_of(psd)
    want = {'round': (2, 4), 'wave': (2, 2), 'star': (1, 10), 'point': (0, 0)}
    for name, (kind, points) in want.items():
        got = frames.get(name)
        ok = got is not None and got[0] == kind and got[1] == points and got[2] == got[3] == specs[name]['content']
        print(f'{"OK  " if ok else "FAIL"} made {name!r}: psd-tools Txt2 frame kind/segments/text {got}')
        if not ok:
            problems.append(f'made {name!r}: {got} != {(kind, points)}')
    opened = reopen(path)
    for node in opened['nodes']:
        if node.get('kind') != 'text':
            continue
        spec = node['text']
        want_mode = specs[node['name']].get('path', {}).get('mode')
        ok = spec.get('path', {}).get('mode') == want_mode
        print(f'{"OK  " if ok else "FAIL"} reopened {node["name"]!r}: path mode {spec.get("path", {}).get("mode")}')
        if not ok:
            problems.append(f'reopened {node["name"]!r}: path mode {spec.get("path", {}).get("mode")} != {want_mode}')
    again, _ = saved(opened['document_id'])
    same = PSDImage.open(again)._record.layer_and_mask_information.tagged_blocks.get_data(b'Txt2') is not None
    a = open(path, 'rb').read()
    b = open(again, 'rb').read()
    ok = same and txt2_bytes(a) == txt2_bytes(b)
    print(f'{"OK  " if ok else "FAIL"} unchanged save keeps the Txt2 block byte for byte')
    if not ok:
        problems.append('unchanged save rewrote Txt2')
    for source in files:
        opened = reopen(source)
        paths = [n['name'] for n in opened['nodes'] if n.get('kind') == 'text' and 'path' in n['text']]
        out, _ = saved(opened['document_id'])
        ok = bool(paths) and txt2_bytes(open(source, 'rb').read()) == txt2_bytes(open(out, 'rb').read())
        print(f'{"OK  " if ok else "FAIL"} {source.split("/")[-1]}: path type layers {paths}, unchanged save keeps Txt2')
        if not ok:
            problems.append(f'{source}: {paths}')
    print(f'{len(problems)} problems')
    return problems


def txt2_bytes(data):
    at = data.find(b'8BIMTxt2')
    if at < 0:
        return None
    size = struct.unpack('>I', data[at + 8:at + 12])[0]
    return data[at + 12:at + 12 + size]


ARTBOARD_KINDS = {1: 'white', 2: 'black', 3: 'transparent', 4: 'custom'}


def psd_artboards(psd):
    out = []
    for layer in psd.descendants():
        if type(layer).__name__ != 'Artboard':
            continue
        data = None
        for key in (Tag.ARTBOARD_DATA1, Tag.ARTBOARD_DATA2, Tag.ARTBOARD_DATA3):
            if key in layer.tagged_blocks:
                data = layer.tagged_blocks.get_data(key)
        kind = ARTBOARD_KINDS.get(int(data.get(b'artboardBackgroundType', 1)), '?')
        clr = data.get(b'Clr ')
        color = [int(round(float(clr.get(k)))) for k in (b'Rd  ', b'Grn ', b'Bl  ')] if clr is not None else [255, 255, 255]
        raw = data.get(b'artboardPresetName', '')
        preset = str(getattr(raw, 'value', raw)).rstrip('\x00')
        left, top, right, bottom = layer.bbox
        children = [c.name for c in layer]
        out.append({'name': layer.name, 'rect': [left, top, right - left, bottom - top], 'background': kind,
                    'color': color, 'preset': preset, 'children': children})
    return out


def node_artboards(nodes):
    out = []
    for n in nodes:
        a = n.get('artboard')
        if not a:
            continue
        r = a['rect']
        children = [c['name'] for c in nodes if c.get('parent_id') == n['id']]
        out.append({'name': n['name'], 'rect': [r['x'], r['y'], r['w'], r['h']], 'background': a['background'],
                    'color': a['color'], 'preset': a.get('preset', ''), 'children': children})
    return out


def same_artboards(label, ours, theirs):
    problems = []
    if len(ours) != len(theirs):
        return [f'{label}: {len(ours)} artboards vs {len(theirs)} in psd-tools']
    for a, b in zip(ours, theirs):
        for key in ('name', 'rect', 'background', 'preset', 'children'):
            if a[key] != b[key]:
                problems.append(f'{label}: {a["name"]!r} {key} {a[key]} vs psd-tools {b[key]}')
        if a['background'] == 'custom' and a['color'] != b['color']:
            problems.append(f'{label}: {a["name"]!r} color {a["color"]} vs psd-tools {b["color"]}')
    return problems


def check_artboards(w, files):
    problems = []

    def export_read(doc):
        exported, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
        blob = w.download(exported['asset_id'], exported['size'])
        w.call('asset.release', {'asset_id': exported['asset_id']})
        out = tempfile.NamedTemporaryFile(suffix='.psd', delete=False)
        out.write(blob)
        out.close()
        return PSDImage.open(out.name)

    d, _ = w.call('document.create', {'width': 64, 'height': 48, 'background': 'transparent'})
    doc = d['document_id']
    rev = 0

    def commit(ops):
        nonlocal rev
        tx = {'schema_version': '1.0', 'transaction_id': f't{rev}', 'document_id': doc, 'expected_revision': rev,
              'origin': 'human', 'label': 'psd-check', 'operations': ops,
              'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}}
        w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev += 1

    commit([{'op': 'layer.create', 'args': {'name': 'Kid'}}])
    snap, _ = w.call('document.snapshot', {'document_id': doc})
    kid = snap['nodes'][-1]['id']
    commit([{'op': 'fill.apply', 'target_id': kid, 'args': {'color': [200, 30, 60, 255], 'rect': {'x': 0, 'y': 0, 'w': 40, 'h': 40}}}])
    commit([{'op': 'artboard.create', 'args': {'layers': [kid], 'rect': {'x': 4, 'y': 4, 'w': 30, 'h': 20}, 'name': 'Phone',
                                                'preset': 'iPhone 15', 'background': 'white'}}])
    commit([{'op': 'artboard.create', 'args': {'rect': {'x': 40, 'y': 4, 'w': 30, 'h': 20}, 'background': 'black'}}])
    commit([{'op': 'artboard.create', 'args': {'rect': {'x': 4, 'y': 30, 'w': 30, 'h': 20}, 'background': 'transparent'}}])
    commit([{'op': 'artboard.create', 'args': {'rect': {'x': 40, 'y': 30, 'w': 30, 'h': 20}, 'background': 'custom',
                                                'color': [18, 108, 200]}}])
    snap, _ = w.call('document.snapshot', {'document_id': doc})
    ours = node_artboards(snap['nodes'])
    again = export_read(doc)
    found = same_artboards('made', ours, psd_artboards(again))
    print(('OK   ' if not found else 'FAIL ') + f'made: {len(ours)} artboards, canvas {again.width}x{again.height}')
    for a in psd_artboards(again):
        print(f'      {a}')
    problems += found
    w.call('document.close', {'document_id': doc})
    for path in files:
        name = path.split('/')[-1]
        psd = PSDImage.open(path)
        source = w.upload(open(path, 'rb').read(), name)
        opened, _ = w.call('document.open', {'asset_id': source})
        w.call('asset.release', {'asset_id': source})
        ours = node_artboards(opened['nodes'])
        found = same_artboards(f'{name} import', ours, psd_artboards(psd))
        if not ours:
            found.append(f'{name} import: no artboards')
        again = export_read(opened['document_id'])
        found += same_artboards(f'{name} export', ours, psd_artboards(again))
        print(('OK   ' if not found else 'FAIL ') + f'{name}: {len(ours)} artboards {[a["rect"] for a in ours]}, '
              f'backgrounds {[a["background"] for a in ours]}, report {opened.get("import_report", {}).get("preserved")}')
        problems += found
        w.call('document.close', {'document_id': opened['document_id']})
    for p in problems:
        print('  ' + p)
    return problems


def fx_items(layer):
    block = layer._record.tagged_blocks.get_data(Tag.SMART_OBJECT_LAYER_DATA1)
    if block is None or b'filterFX' not in block.data:
        return None, []
    style = block.data[b'filterFX']
    return style, list(style[b'filterFXList'])


def fx_value(v):
    for attr in ('value', 'enum'):
        if hasattr(v, attr):
            v = getattr(v, attr)
    return v.decode() if isinstance(v, bytes) else v


def fx_masks(psd):
    blocks = psd._record.layer_and_mask_information.tagged_blocks
    found = blocks.get_data(Tag.FILTER_EFFECTS2) or blocks.get_data(Tag.FILTER_EFFECTS1)
    out = {}
    for e in found or []:
        if e.extra is None:
            out[e.uuid] = None
            continue
        t, l, b, r = e.extra.rectangle
        data = decompress(e.extra.data, Compression(e.extra.compression), r - l, b - t, 8, 2)
        out[e.uuid] = np.frombuffer(data, np.uint8).reshape(b - t, r - l)
    return out


def check_smart_filters(w, files):
    problems = []

    def export_read(doc, fmt):
        exported, _ = w.call('document.export', {'document_id': doc, 'format': fmt})
        blob = w.download(exported['asset_id'], exported['size'])
        w.call('asset.release', {'asset_id': exported['asset_id']})
        out = tempfile.NamedTemporaryFile(suffix='.' + fmt, delete=False)
        out.write(blob)
        out.close()
        return out.name, PSDImage.open(out.name)

    d, _ = w.call('document.create', {'width': 64, 'height': 40, 'background': 'transparent'})
    doc = d['document_id']
    layer = d['nodes'][0]['id']
    rev = 0

    def commit(ops):
        nonlocal rev
        tx = {'schema_version': '1.0', 'transaction_id': f't{rev}', 'document_id': doc, 'expected_revision': rev,
              'origin': 'human', 'label': 'psd-check', 'operations': [dict(o, target_id=layer) for o in ops],
              'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}}
        w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev += 1

    commit([{'op': 'gradient.apply', 'args': {'kind': 'linear', 'x0': 0, 'y0': 0, 'x1': 64, 'y1': 40, 'from': [230, 40, 20, 255],
                                              'to': [20, 60, 240, 255], 'opacity': 1}}])
    commit([{'op': 'layer.smart.convert', 'args': {}}])
    commit([{'op': 'filter.apply', 'args': {'kind': 'gaussian_blur', 'radius': 2.5}}])
    commit([{'op': 'filter.apply', 'args': {'kind': 'motion_blur', 'angle': 30, 'distance': 6}}])
    commit([{'op': 'filter.apply', 'args': {'kind': 'rough_pastels', 'stroke_length': 6, 'stroke_detail': 4, 'relief': 20}}])
    commit([{'op': 'layer.smart.filter.set', 'args': {'index': 1, 'blend': 'multiply', 'opacity': 0.5}}])
    commit([{'op': 'layer.smart.mask.add', 'args': {}}])
    commit([{'op': 'fill.apply', 'args': {'channel': 'filter_mask', 'color': [0, 0, 0, 255], 'rect': {'x': 0, 'y': 0, 'w': 24, 'h': 40}}}])
    snap, _ = w.call('document.snapshot', {'document_id': doc})
    ours = snap['nodes'][0]['smart']['filters']
    mask = np.frombuffer(w.call('mask.read', {'document_id': doc, 'layer_id': layer, 'filter': True,
                                              'rect': {'x': 0, 'y': 0, 'w': 64, 'h': 40}})[1], np.uint8).reshape(40, 64)
    want = [('Gaussian Blur...', b'GsnB', 'Nrml', 100.0), ('Motion Blur...', b'MtnB', 'Mltp', 50.0),
            ('Filter Gallery...', b'GEfc', 'Nrml', 100.0)]
    for fmt in ('psd', 'psb'):
        path, again = export_read(doc, fmt)
        found = []
        smart = [l for l in again.descendants() if l.kind == 'smartobject']
        style, items = fx_items(smart[0]) if smart else (None, [])
        got = [(str(fx_value(i[b'Nm  '])).rstrip('\x00'), i[b'Fltr'].classID, fx_value(i[b'blendOptions'][b'Md  ']),
                float(fx_value(i[b'blendOptions'][b'Opct']))) for i in items]
        if got != want:
            found.append(f'{fmt}: filterFX {got} vs {want}')
        if items and float(fx_value(items[0][b'Fltr'][b'Rds '])) != 2.5:
            found.append(f'{fmt}: Gaussian Blur radius {fx_value(items[0][b"Fltr"][b"Rds "])}')
        placed = smart[0]._record.tagged_blocks.get_data(Tag.SMART_OBJECT_LAYER_DATA1).data[b'placed'] if smart else None
        masks = fx_masks(again)
        theirs = masks.get(str(fx_value(placed)).rstrip('\x00')) if placed is not None else None
        if theirs is None or not np.array_equal(theirs, mask):
            found.append(f'{fmt}: FEid mask for {fx_value(placed)!r} missing or different (entries {list(masks)})')
        source = w.upload(open(path, 'rb').read(), 'again.' + fmt)
        opened, _ = w.call('document.open', {'asset_id': source})
        w.call('asset.release', {'asset_id': source})
        back = opened['nodes'][0]['smart']['filters']
        if [f['args'] for f in back] != [f['args'] for f in ours]:
            found.append(f'{fmt}: reopened filters differ')
        w.call('document.close', {'document_id': opened['document_id']})
        print(('OK   ' if not found else 'FAIL ') + f'made ({fmt}): {got}, mask {int((theirs == 0).sum()) if theirs is not None else "-"} black pixels')
        problems += found
    w.call('document.close', {'document_id': doc})
    for path in files:
        name = path.split('/')[-1]
        psd = PSDImage.open(path)
        source = w.upload(open(path, 'rb').read(), name)
        opened, _ = w.call('document.open', {'asset_id': source})
        w.call('asset.release', {'asset_id': source})
        found = []
        theirs = [fx_items(l)[1] for l in psd.descendants() if l.kind == 'smartobject']
        nodes = [n for n in opened['nodes'] if 'smart' in n]
        names = [[str(fx_value(i[b'Nm  '])).rstrip('\x00') for i in items] for items in theirs if items]
        kinds = [[f['args']['kind'] for f in n['smart'].get('filters', [])] for n in nodes if n['smart'].get('filters')]
        if [len(n) for n in names] != [len(k) for k in kinds]:
            found.append(f'{name}: {names} vs {kinds}')
        _, again = export_read(opened['document_id'], 'psd')
        after = [[str(fx_value(i[b'Nm  '])).rstrip('\x00') for i in fx_items(l)[1]] for l in again.descendants()
                 if l.kind == 'smartobject' and fx_items(l)[1]]
        if after != names:
            found.append(f'{name}: exported {after} vs {names}')
        if fx_masks(again).keys() != fx_masks(psd).keys():
            found.append(f'{name}: FEid entries {list(fx_masks(again))} vs {list(fx_masks(psd))}')
        print(('OK   ' if not found else 'FAIL ') + f'{name}: {names} -> {kinds}')
        problems += found
        w.call('document.close', {'document_id': opened['document_id']})
    for p in problems:
        print('  ' + p)
    return problems

def raw_blocks(blob, key):
    out = []
    at = blob.find(b'8BIM' + key)
    while at >= 0:
        size = struct.unpack('>I', blob[at + 8:at + 12])[0]
        out.append(blob[at + 12:at + 12 + size])
        at = blob.find(b'8BIM' + key, at + 12 + size)
    return out


def linked_ids(psd):
    ids = set()
    for tag in (Tag.LINKED_LAYER1, Tag.LINKED_LAYER2, Tag.LINKED_LAYER3, Tag.LINKED_LAYER_EXTERNAL):
        for item in (psd.tagged_blocks.get_data(tag) or []) if psd.tagged_blocks else []:
            ids.add(str(item.uuid).rstrip('\x00'))
    return ids


def object_identity(blob, psd, name):
    layer = next((l for l in psd.descendants() if l.name == name), None)
    if layer is None:
        return None
    out = {'kind': layer.kind, 'uuid': None, 'file': None, 'transform': None, 'block': None}
    if layer.kind == 'smartobject':
        so = layer.smart_object
        out['uuid'] = str(so.unique_id).rstrip('\x00')
        out['file'] = so.filename
        out['link'] = so.kind
        data = layer._record.tagged_blocks.get_data(Tag.SMART_OBJECT_LAYER_DATA2) or \
            layer._record.tagged_blocks.get_data(Tag.SMART_OBJECT_LAYER_DATA1)
        desc = data.data if data is not None else {}
        out['transform'] = [float(v) for v in desc[b'Trnf']] if b'Trnf' in desc else None
        needle = out['uuid'].encode('utf-16-be')
        for key in (b'SoLE', b'SoLd'):
            for raw in raw_blocks(blob, key):
                if needle in raw:
                    out['block'] = key.decode() + ':' + hashlib.sha256(raw).hexdigest()[:16]
    pixels = np.array(layer.topil().convert('RGBA')) if layer.bbox[2] > layer.bbox[0] else np.zeros((0, 0, 4), np.uint8)
    out['pixels'] = f'{layer.bbox} ' + hashlib.sha256(pixels.tobytes()).hexdigest()[:16]
    return out


def check_identity(w, files):
    path = files[0] if files else None
    if not path:
        print('identity: give placedLayer.psd')
        return ['no file']
    target = 'linked-png'
    problems = []
    data = open(path, 'rb').read()
    original = object_identity(data, PSDImage.open(path), target)
    state = {'w': w}

    def opened(result):
        state['doc'] = result['document_id']
        state['rev'] = result.get('revision', 0)
        state['ids'] = {n['name']: n['id'] for n in result['nodes']}
        return result

    source = w.upload(data, path.split('/')[-1])
    opened(w.call('document.open', {'asset_id': source})[0])
    w.call('asset.release', {'asset_id': source})

    def export():
        exported, _ = state['w'].call('document.export', {'document_id': state['doc'], 'format': 'psd'})
        blob = state['w'].download(exported['asset_id'], exported['size'])
        state['w'].call('asset.release', {'asset_id': exported['asset_id']})
        out = tempfile.NamedTemporaryFile(suffix='.psd', delete=False)
        out.write(blob)
        out.close()
        psd = PSDImage.open(out.name)
        return object_identity(blob, psd, target), linked_ids(psd), exported.get('export_report', {})

    def commit(layer, op, args, binary=b''):
        tx = {'schema_version': '1.0', 'transaction_id': f'id{state["rev"]}', 'document_id': state['doc'],
              'expected_revision': state['rev'], 'origin': 'human', 'label': 'psd-check',
              'operations': [{'op': op, 'target_id': state['ids'][layer], 'args': args}],
              'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}}
        result, _ = state['w'].call('edit.commit', {'document_id': state['doc'], 'transaction': tx}, binary)
        state['rev'] = result['revision']

    def step(method):
        result, _ = state['w'].call(method, {'document_id': state['doc'], 'expected_revision': state['rev']})
        state['rev'] = result['revision']

    def restart():
        state['w'].stop()
        state['w'] = Worker(state['w'].path, state['w'].data_dir)
        journals = state['w'].call('journal.list', {})[0]['journals']
        opened(state['w'].call('document.recover', {'journal_id': journals[0]['journal_id']})[0])

    def expect(label, want, fields=('kind', 'uuid', 'file', 'transform', 'block', 'pixels')):
        got, ids, report = export()
        found = [f'{f} {got.get(f)!r} vs {want.get(f)!r}' for f in fields if got.get(f) != want.get(f)]
        linked = sorted(ids)
        print(('OK   ' if not found else 'FAIL ') + f'{label}: {got["kind"]}, {got.get("block")}, file {got.get("file")!r}, '
              f'links {len(linked)}')
        problems.extend(f'{label}: {f}' for f in found)
        return got, ids, report

    print(f'     original: {original}')
    expect('direct save', original)
    commit('Background', 'fill.apply', {'color': [10, 200, 30, 255], 'rect': {'x': 0, 'y': 0, 'w': 32, 'h': 32}})
    expect('after filling another layer', original)
    try:
        commit(target, 'fill.apply', {'color': [250, 0, 0, 255], 'rect': {'x': 0, 'y': 0, 'w': 256, 'h': 256}})
        problems.append('fill on the linked smart object was not refused')
        print('FAIL fill on the linked smart object was applied')
    except RuntimeError as e:
        print(f'OK   fill on the linked smart object refused: {str(e)[:90]}')
    expect('after the refused fill', original)
    commit(target, 'layer.rasterize', {})
    rasterized = dict(original, kind='pixel', uuid=None, file=None, transform=None, block=None)
    expect('after Rasterize', rasterized)
    commit(target, 'fill.apply', {'color': [250, 0, 0, 255], 'rect': {'x': 0, 'y': 0, 'w': 256, 'h': 256}})
    step('edit.undo')
    expect('after fill + undo on the rasterized layer', rasterized)
    step('edit.undo')
    expect('after undoing Rasterize', original)
    step('edit.redo')
    expect('after redoing Rasterize', rasterized)
    step('edit.undo')
    restart()
    expect('after worker restart and recovery (Rasterize undone)', original)
    canvas = np.zeros((256, 256, 4), np.uint8)
    result, raw = state['w'].call('layer.read', {'document_id': state['doc'], 'layer_id': state['ids'][target],
                                                 'rect': {'x': 0, 'y': 0, 'w': 256, 'h': 256}})
    r = result['rect']
    canvas[r['y']:r['y'] + r['h'], r['x']:r['x'] + r['w']] = np.frombuffer(raw, np.uint8).reshape(r['h'], r['w'], 4)
    commit(target, 'layer.smart.replace', {'w': 256, 'h': 256, 'binary_index': 0}, canvas.tobytes())
    replaced, ids, _ = expect('after Replace Contents with identical pixels', original, ('kind', 'pixels'))
    if replaced['uuid'] == original['uuid'] or replaced['block'] == original['block'] or original['uuid'] in ids:
        problems.append(f'Replace Contents: old link still written ({replaced}, links {sorted(ids)})')
        print('FAIL Replace Contents kept the old link')
    else:
        print(f'OK   Replace Contents points to the new contents {replaced["uuid"]} ({replaced["block"]}); old link gone')
    restart()
    again, _, _ = expect('after Replace Contents and recovery', replaced)
    state['w'].call('document.close', {'document_id': state['doc']})
    for p in problems:
        print('  ' + p)
    return problems


def main():
    worker_path, mode, files = sys.argv[1], sys.argv[2], sys.argv[3:]
    w = Worker(worker_path)
    if mode == 'artboards':
        problems = check_artboards(w, files)
        w.proc.stdin.close()
        w.proc.wait()
        sys.exit(1 if problems else 0)
    if mode == 'text':
        problems = check_text(w, files)
        w.proc.stdin.close()
        w.proc.wait()
        sys.exit(1 if problems else 0)
    if mode == 'text-path':
        problems = check_text_path(w, files)
        w.proc.stdin.close()
        w.proc.wait()
        sys.exit(1 if problems else 0)
    if mode == 'identity':
        problems = check_identity(w, files)
        sys.exit(1 if problems else 0)
    if mode == 'smart-filters':
        problems = check_smart_filters(w, files)
        w.proc.stdin.close()
        w.proc.wait()
        sys.exit(1 if problems else 0)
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
        if mode in ('roundtrip', 'roundtrip-psb'):
            large = mode == 'roundtrip-psb'
            exported, _ = w.call('document.export', {'document_id': doc, 'format': 'psb' if large else 'psd'})
            blob = w.download(exported['asset_id'], exported['size'])
            out = tempfile.NamedTemporaryFile(suffix='.psb' if large else '.psd', delete=False)
            out.write(blob)
            out.close()
            again = PSDImage.open(out.name)
            if again.version != (2 if large else 1):
                problems.append(f'export: version {again.version}')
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
