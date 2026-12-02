#!/usr/bin/env python3
import sys
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'docs' / 'readme'

W, H = 1280, 720
SANS = "-apple-system, 'Segoe UI', 'Helvetica Neue', Arial, 'PingFang SC', 'Noto Sans CJK SC', 'Microsoft YaHei', sans-serif"
MONO = "ui-monospace, 'SF Mono', Menlo, Consolas, 'Liberation Mono', monospace"

THEMES = {
    'dark': {
        'bg0': '#0f1c42', 'bg1': '#070b16', 'grid': '#ffffff', 'grid_op': '0.03',
        'box': '#0c1428', 'bar': '#111b35', 'chip': '#1a2650', 'line': '#ffffff', 'line_op': '0.10',
        'ink': '#e6eeff', 'muted': '#93a3c4', 'dim': '#5f6f92', 'edge': '#b7c3df',
        'page': '#38e4ff', 'back': '#8c63ff', 'work': '#ff5fa2', 'run': '#7f8db0', 'gold': '#ffb054',
        'spectrum': ['#38e4ff', '#8c63ff', '#ff5fa2', '#ffb054'],
    },
    'light': {
        'bg0': '#ffffff', 'bg1': '#f3f6fc', 'grid': '#0b1328', 'grid_op': '0.035',
        'box': '#ffffff', 'bar': '#f4f6fb', 'chip': '#e6ebf6', 'line': '#0b1328', 'line_op': '0.14',
        'ink': '#0b1328', 'muted': '#475676', 'dim': '#7a87a6', 'edge': '#3d4a68',
        'page': '#0a8fb0', 'back': '#6a45e0', 'work': '#d02d78', 'run': '#5f6f92', 'gold': '#c26a00',
        'spectrum': ['#0a8fb0', '#6a45e0', '#d02d78', '#c26a00'],
    },
}

TEXT = {
    'en': {
        'title': 'Dopame Prism architecture',
        'legend': [('solid', 'data'), ('dash', 'check'), ('down', 'depends on')],
        'runtime': 'DOPAME RUNTIME',
        'hosts': 'acdev · acdes',
        'page': ('page isolate', 'V8 · React 19 · TypeScript'),
        'back': ('app backend', 'Bun'),
        'work': ('editor-worker', 'C++17'),
        'rpc': '/rpc op',
        'receipt': 'receipt',
        'spawn': 'spawn',
        'golden': 'golden check · diff ≤ 1',
        'gpu': 'GPU display',
        'more': '+6',
        'supervisor': 'supervisor',
        'disk': 'DISK',
        'disk_chips': ['journal', 'PSD', 'PNG', 'JPEG', 'PDF'],
        'fsync': 'fsync every step',
    },
    'zh': {
        'title': 'Dopame Prism 架构',
        'legend': [('solid', '数据'), ('dash', '核对'), ('down', '依赖方向')],
        'runtime': 'DOPAME 运行时',
        'hosts': 'acdev · acdes',
        'page': ('页面 isolate', 'V8 · React 19 · TypeScript'),
        'back': ('App Backend', 'Bun'),
        'work': ('editor-worker', 'C++17'),
        'rpc': '/rpc op',
        'receipt': '回执',
        'spawn': '拉起',
        'golden': 'golden 对拍 · 差 ≤ 1',
        'gpu': 'GPU 显示',
        'more': '+6',
        'supervisor': '看护',
        'disk': '磁盘',
        'disk_chips': ['日志', 'PSD', 'PNG', 'JPEG', 'PDF'],
        'fsync': '每步 fsync',
    },
}

ROW_H, GAP = 40, 8
TOP = 198


def row_y(i, span=1):
    return TOP + i * (ROW_H + GAP), span * ROW_H + (span - 1) * GAP


RUNTIME = dict(x=24, y=96, w=536, h=600)
PAGE = dict(x=64, y=138, w=480, h=452)
BACK = dict(x=610, y=138, w=208, h=256)
WORK = dict(x=896, y=138, w=364, h=452)
DISK = dict(x=896, y=640, w=364, h=56)

PAGE_ROWS = [
    ('ui/', 6, ['menus', 'dialogs', 'panels', 'viewport']),
    ('actions/', 5, ['core', 'layers', 'paint', 'filters', '@more']),
    ('state/', 4, ['slices', 'presets']),
    ('session/', 3, ['receipt', 'history', 'verify', 'tempDoc']),
    ('render/', 3, ['gpu/', 'WGSL', 'cpu/']),
    ('paint/', 2, ['dabs', 'dynamics']),
    ('platform/ formats/', 1, ['rpc', 'prefs', 'pdf']),
    ('model/', 0, ['wire/', 'ops', 'layerTree', 'display']),
]

BACK_ROWS = [
    ('worker.ts', 0, 1, [['@supervisor']]),
    ('frames.ts', 1, 1, [['DPF1']]),
    ('server.ts', 2, 2, [['/rpc', '/health'], ['/agent 501']]),
]

WORK_ROWS = [
    ('worker/', 0, 2, [['main', 'service'], ['methods/']]),
    ('document/', 2, 2, [['kernel/', 'ops/', 'args/', 'psd/'], ['!Kernel', 'History', 'Persistence'], ['Readers', 'Exporters']]),
    ('operators/', 4, 1, [['paint/', 'filter/', 'style/', '+5']]),
    ('assets/', 5, 1, [['codecs/', 'psd/', 'store/']]),
    (None, 6, 1, ['text/', 'color/']),
    (None, 7, 1, ['model/', 'base/']),
]

RUNTIME_CHIPS = ['WebGPU', '2D canvas', 'V8', 'acde: modules', 'unix socket']


def width(s, size, mono=False):
    w = 0.0
    for ch in s:
        if ord(ch) > 0x2e80:
            w += size
        elif mono:
            w += size * 0.6
        elif ch in 'il.,:;|!\'` ':
            w += size * 0.3
        elif ch in 'mwMW@':
            w += size * 0.85
        elif ch.isupper() or ch.isdigit():
            w += size * 0.64
        else:
            w += size * 0.54
    return w


class Svg:
    def __init__(self, theme, lang):
        self.c = THEMES[theme]
        self.t = TEXT[lang]
        self.parts = []

    def add(self, s):
        self.parts.append(s)

    def text(self, x, y, s, size=13, fill=None, mono=False, weight=None, anchor='start', spacing=None, extra=''):
        attrs = [f'x="{x:g}"', f'y="{y:g}"', f'font-size="{size}"', f'fill="{fill or self.c["ink"]}"']
        if mono:
            attrs.append(f'font-family="{MONO}"')
        if weight:
            attrs.append(f'font-weight="{weight}"')
        if anchor != 'start':
            attrs.append(f'text-anchor="{anchor}"')
        if spacing:
            attrs.append(f'letter-spacing="{spacing}"')
        self.add(f'<text {" ".join(attrs)}{extra}>{escape(s)}</text>')

    def rect(self, x, y, w, h, rx, fill, stroke=None, stroke_op=None, sw=1, dash=None, fill_op=None):
        a = f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="{rx}" fill="{fill}"'
        if fill_op:
            a += f' fill-opacity="{fill_op}"'
        if stroke:
            a += f' stroke="{stroke}" stroke-width="{sw}"'
            if stroke_op:
                a += f' stroke-opacity="{stroke_op}"'
            if dash:
                a += f' stroke-dasharray="{dash}"'
        self.add(a + '/>')

    def chip(self, x, cy, label, accent=None, strong=False):
        mono = label.endswith('/') or label.startswith('/') or '×' in label
        size = 12
        w = width(label, size, mono) + 15
        if strong:
            self.rect(x, cy - 11, w, 22, 11, accent, fill_op='0.16', stroke=accent, stroke_op='0.7')
            self.text(x + w / 2, cy + 4.3, label, size, accent, mono, weight='600', anchor='middle')
        else:
            self.rect(x, cy - 11, w, 22, 11, self.c['chip'], stroke=self.c['line'], stroke_op=self.c['line_op'])
            self.text(x + w / 2, cy + 4.3, label, size, self.c['ink'] if not mono else self.c['muted'], mono, anchor='middle')
        return w

    def chips(self, x, cy, labels, accent, limit):
        for raw in labels:
            strong = raw.startswith('!')
            label = raw.lstrip('!')
            if label.startswith('@'):
                label = self.t[label[1:]]
            w = self.chip(x, cy, label, accent, strong)
            x += w + 6
        if x - 6 > limit + 0.5:
            print(f'overflow: {labels} ends at {x - 6:.0f} > {limit}', file=sys.stderr)

    def process(self, box, key, accent):
        c = self.c
        self.rect(box['x'], box['y'], box['w'], box['h'], 14, c['box'], stroke=accent, stroke_op='0.55', sw=1.5, fill_op='0.92')
        self.rect(box['x'] + 1, box['y'] + 1, box['w'] - 2, 4, 2, accent, fill_op='0.85')
        title, sub = self.t[key]
        self.text(box['x'] + 16, box['y'] + 32, title, 17, c['ink'], weight='700')
        tw = width(title, 17) * 1.1 + 10
        self.text(box['x'] + 16 + tw, box['y'] + 32, sub, 13, c['muted'])

    def bar(self, x, y, w, h, accent):
        self.rect(x, y, w, h, 9, self.c['bar'], stroke=self.c['line'], stroke_op=self.c['line_op'])
        self.rect(x, y + 8, 3, h - 16, 1.5, accent, fill_op='0.9')

    def arrow(self, pts, color, marker_end=True, marker_start=False, dash=None, sw=1.6):
        d = 'M' + ' L'.join(f'{x:g},{y:g}' for x, y in pts)
        a = f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{sw}" stroke-linejoin="round"'
        if dash:
            a += f' stroke-dasharray="{dash}"'
        mid = 'g' if color == self.c['gold'] else 'a'
        if marker_end:
            a += f' marker-end="url(#{mid})"'
        if marker_start:
            a += f' marker-start="url(#{mid})"'
        self.add(a + '/>')


def render(theme, lang):
    s = Svg(theme, lang)
    c, t = s.c, s.t
    s.add(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" font-family="{SANS}">')
    s.add('<defs>')
    for mid, col in (('a', c['edge']), ('g', c['gold'])):
        s.add(f'<marker id="{mid}" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse">'
              f'<path d="M0,0 L10,5 L0,10 z" fill="{col}"/></marker>')
    s.add(f'<radialGradient id="bg" cx="0.68" cy="0.38" r="0.85"><stop offset="0" stop-color="{c["bg0"]}"/>'
          f'<stop offset="1" stop-color="{c["bg1"]}"/></radialGradient>')
    stops = ''.join(f'<stop offset="{i / (len(c["spectrum"]) - 1):g}" stop-color="{col}"/>' for i, col in enumerate(c['spectrum']))
    s.add(f'<linearGradient id="sp" x1="0" x2="1" y1="0" y2="0">{stops}</linearGradient>')
    s.add(f'<pattern id="grid" width="32" height="32" patternUnits="userSpaceOnUse"><path d="M32 0 H0 V32" fill="none" '
          f'stroke="{c["grid"]}" stroke-opacity="{c["grid_op"]}" stroke-width="1"/></pattern>')
    s.add('</defs>')
    s.rect(0, 0, W, H, 18, 'url(#bg)')
    s.rect(0, 0, W, H, 18, 'url(#grid)')

    s.text(32, 54, t['title'], 24, c['ink'], weight='700')
    s.rect(32, 70, 220, 3, 1.5, 'url(#sp)')
    lx = W - 32
    for kind, label in reversed(t['legend']):
        lw = width(label, 13)
        s.text(lx, 54, label, 13, c['muted'], anchor='end')
        lx -= lw + 10
        if kind == 'down':
            s.arrow([(lx - 8, 40), (lx - 8, 56)], c['edge'])
            lx -= 16
        else:
            s.arrow([(lx - 30, 50), (lx, 50)], c['gold'] if kind == 'dash' else c['edge'], dash='5 4' if kind == 'dash' else None)
            lx -= 30
        lx -= 22

    rt = RUNTIME
    s.rect(rt['x'], rt['y'], rt['w'], rt['h'], 16, c['run'], stroke=c['run'], stroke_op='0.6', sw=1.2, dash='6 5', fill_op='0.06')
    s.text(rt['x'] + 18, rt['y'] + 26, t['runtime'], 12, c['muted'], weight='700', spacing='2.4')
    s.text(rt['x'] + rt['w'] - 18, rt['y'] + 26, t['hosts'], 12, c['dim'], mono=True, anchor='end')

    s.process(PAGE, 'page', c['page'])
    bx, bw = PAGE['x'] + 12, PAGE['w'] - 24
    label_w = 172
    for i, (label, rank, chips) in enumerate(PAGE_ROWS):
        y, h = row_y(i)
        s.bar(bx, y, bw, h, c['page'])
        s.text(bx + 14, y + h / 2 + 4.5, label, 13.5, c['page'], mono=True, weight='600')
        chips = [t['more'] if ch == '@more' else ch for ch in chips]
        s.chips(bx + label_w, y + h / 2, chips, c['page'], bx + bw - 30)
        s.text(bx + bw - 12, y + h / 2 + 4.5, str(rank), 12.5, c['dim'], mono=True, anchor='end')

    chip_y = rt['y'] + rt['h'] - 56
    s.rect(bx - 12, chip_y - 22, PAGE['w'], 44, 12, c['run'], fill_op='0.10', stroke=c['run'], stroke_op='0.35')
    x = bx + 4
    gpu_chip = None
    for label in RUNTIME_CHIPS:
        w = s.chip(x, chip_y, label)
        if gpu_chip is None:
            gpu_chip = (x, w)
        x += w + 8

    ry, rh = row_y(4)
    lane = rt['x'] + 22
    s.arrow([(bx, ry + rh / 2), (lane, ry + rh / 2), (lane, chip_y), (gpu_chip[0] - 2, chip_y)], c['edge'])
    gx, gy = lane - 8, (ry + rh / 2 + chip_y) / 2
    s.text(gx, gy, t['gpu'], 12.5, c['muted'], anchor='middle', extra=f' transform="rotate(-90 {gx:g} {gy:g})"')

    s.process(BACK, 'back', c['back'])
    kx, kw = BACK['x'] + 12, BACK['w'] - 24
    for label, i, span, lines in BACK_ROWS:
        y, h = row_y(i, span)
        s.bar(kx, y, kw, h, c['back'])
        s.text(kx + 14, y + 25, label, 13.5, c['back'], mono=True, weight='600')
        if span == 1:
            s.chips(kx + 96, y + h / 2, lines[0], c['back'], kx + kw - 8)
            continue
        for j, line in enumerate(lines):
            s.chips(kx + 14, y + 50 + j * 27, line, c['back'], kx + kw - 8)

    s.process(WORK, 'work', c['work'])
    wx, ww = WORK['x'] + 12, WORK['w'] - 24
    for label, i, span, lines in WORK_ROWS:
        y, h = row_y(i, span)
        if label is None:
            cw = (ww - (len(lines) - 1) * 8) / len(lines)
            for j, name in enumerate(lines):
                cx = wx + j * (cw + 8)
                s.bar(cx, y, cw, h, c['work'])
                s.text(cx + cw / 2 + 2, y + h / 2 + 4.5, name, 13.5, c['work'], mono=True, weight='600', anchor='middle')
            continue
        s.bar(wx, y, ww, h, c['work'])
        s.text(wx + 14, y + (25 if span > 1 else h / 2 + 4.5), label, 13.5, c['work'], mono=True, weight='600')
        n = len(lines)
        step = 27 if n > 2 else 28
        for j, line in enumerate(lines):
            cy = y + h / 2 + (j - (n - 1) / 2) * step
            s.chips(wx + 100, cy, line, c['work'], wx + ww - 8)

    page_right = bx + bw
    back_left, back_right = kx, kx + kw
    work_left = wx

    sy, sh = row_y(3)
    up, down = sy + sh / 2 - 9, sy + sh / 2 + 9
    s.arrow([(page_right, up), (back_left, up)], c['edge'])
    s.arrow([(back_left, down), (page_right, down)], c['edge'])
    mid = (page_right + back_left) / 2
    s.text(mid, up - 7, t['rpc'], 12.5, c['muted'], mono=True, anchor='middle')
    s.text(mid, down + 17, t['receipt'], 12.5, c['muted'], anchor='middle')

    y0, h0 = row_y(0)
    y1, h1 = row_y(1)
    mid2 = (back_right + work_left) / 2
    s.arrow([(back_right, y0 + h0 / 2), (work_left, y0 + h0 / 2)], c['edge'])
    s.text(mid2, y0 + h0 / 2 - 8, t['spawn'], 12.5, c['muted'], anchor='middle')
    s.arrow([(back_right, y1 + h1 / 2), (work_left, y1 + h1 / 2)], c['edge'], marker_start=True)
    s.text(mid2, y1 + h1 / 2 - 8, 'DPF1', 12.5, c['muted'], mono=True, anchor='middle')
    s.text(mid2, y1 + h1 / 2 + 18, 'stdio', 12.5, c['muted'], mono=True, anchor='middle')

    gy0, gh = row_y(4)
    gyl = gy0 + gh / 2
    s.arrow([(page_right, gyl), (work_left, gyl)], c['gold'], marker_start=True, dash='6 5')
    s.text((page_right + work_left) / 2, gyl + 22, t['golden'], 13, c['gold'], anchor='middle', weight='600')

    dk = DISK
    s.rect(dk['x'], dk['y'], dk['w'], dk['h'], 14, c['run'], stroke=c['run'], stroke_op='0.6', sw=1.2, dash='6 5', fill_op='0.06')
    s.text(dk['x'] + 18, dk['y'] + dk['h'] / 2 + 4.5, t['disk'], 12, c['muted'], weight='700', spacing='2.4')
    x = dk['x'] + 18 + width(t['disk'], 12) * 1.25 + 24
    for label in t['disk_chips']:
        x += s.chip(x, dk['y'] + dk['h'] / 2, label) + 8
    ax = WORK['x'] + WORK['w'] / 2
    s.arrow([(ax, WORK['y'] + WORK['h']), (ax, dk['y'])], c['edge'], marker_start=True)
    s.text(ax + 10, (WORK['y'] + WORK['h'] + dk['y']) / 2 + 4.5, t['fsync'], 12.5, c['muted'])
    s.add('</svg>')
    return '\n'.join(s.parts) + '\n'


def main():
    for lang, suffix in (('en', ''), ('zh', '.zh-CN')):
        for theme, name in (('dark', 'architecture'), ('light', 'architecture-light')):
            (OUT / f'{name}{suffix}.svg').write_text(render(theme, lang), encoding='utf-8')
            print(OUT / f'{name}{suffix}.svg')


if __name__ == '__main__':
    main()
