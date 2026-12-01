#!/usr/bin/env python3 -I
# Writes a large layered PSD for open-path measurements, using the worker itself:
#   tools/make-layered-psd.py <editor-worker> <size> <layers> <out.psd> [--deep] [--masks] [--alphas]
# Each layer is a gradient with monochrome noise (so RLE barely shrinks it); layer 2 is moved partly off the canvas,
# layer 3 mostly off the other corner, the last layer is left empty. --deep converts the document to 16 bits.
# --masks gives every layer a pixel mask from an antialiased ellipse that covers most of the canvas; --alphas saves
# the same ellipses as alpha channels (one per layer).
import importlib.util
import os
import sys

spec = importlib.util.spec_from_file_location('measure_open', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'measure-open.py'))
measure_open = importlib.util.module_from_spec(spec)
spec.loader.exec_module(measure_open)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    deep = '--deep' in sys.argv
    masks = '--masks' in sys.argv
    alphas = '--alphas' in sys.argv
    if len(args) != 4:
        raise SystemExit('usage: make-layered-psd.py <editor-worker> <size> <layers> <out.psd> [--deep] [--masks] [--alphas]')
    worker, size, count, out = args[0], int(args[1]), int(args[2]), args[3]
    w = measure_open.Worker(worker)
    w.call('session.handshake', {'client': 'make-layered-psd', 'protocol_versions': ['1.0']})
    reply, _ = w.call('document.create', {'name': 'layered', 'width': size, 'height': size})
    doc = reply['result']['document_id']
    rev = reply['result']['revision']
    ids = [reply['result']['nodes'][0]['id']]

    def commit(ops):
        nonlocal rev
        tx = {'schema_version': '1.0', 'transaction_id': f'tx{rev}', 'document_id': doc, 'expected_revision': rev, 'origin': 'human',
              'label': 'make', 'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}, 'operations': ops}
        r, _ = w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev = r['result']['revision']
        return r['result']

    for i in range(1, count):
        before = set(n['id'] for n in w.call('document.snapshot', {'document_id': doc})[0]['result']['nodes'])
        commit([{'op': 'layer.create', 'target_id': '', 'args': {'name': f'Layer {i + 1}'}}])
        after = w.call('document.snapshot', {'document_id': doc})[0]['result']['nodes']
        ids.append(next(n['id'] for n in after if n['id'] not in before))
    for i, layer in enumerate(ids[:-1] if count > 1 else ids):
        hue = (i * 37) % 200
        commit([{'op': 'gradient.apply', 'target_id': layer,
                 'args': {'kind': 'linear', 'x0': 0, 'y0': 0, 'x1': size, 'y1': size * (i + 1) // count,
                          'from': [20 + hue, 40, 90, 255], 'to': [250, 200 - hue // 2, 120, 160 + i * 10 % 95], 'opacity': 1}}])
        commit([{'op': 'filter.apply', 'target_id': layer, 'args': {'kind': 'add_noise', 'amount': 0.06, 'monochromatic': True, 'seed': 7 + i}}])
        if i == 1:
            commit([{'op': 'layer.translate', 'target_id': layer, 'args': {'dx': size // 3 + 77, 'dy': -(size // 5) - 13}}])
        if i == 2:
            commit([{'op': 'layer.translate', 'target_id': layer, 'args': {'dx': -(size * 3 // 4) + 5, 'dy': size // 2 + 3}}])
    if masks or alphas:
        for i, layer in enumerate(ids):
            inset = size // 40 * (i + 1)
            commit([{'op': 'selection.set', 'target_id': '', 'args': {'mode': 'replace', 'antialias': True, 'feather': 0,
                     'shape': {'kind': 'ellipse', 'x': inset, 'y': inset // 2, 'w': size - 2 * inset, 'h': size - inset}}}])
            if masks:
                commit([{'op': 'mask.add', 'target_id': layer, 'args': {'from': 'selection'}}])
            if alphas:
                commit([{'op': 'channel.save', 'target_id': '', 'args': {'name': f'Alpha {i + 1}'}}])
        commit([{'op': 'selection.clear', 'target_id': '', 'args': {}}])
    if deep:
        commit([{'op': 'image.mode', 'target_id': '', 'args': {'depth': 16}}])
        commit([{'op': 'adjust.apply', 'target_id': ids[0], 'args': {'kind': 'levels', 'out_white': 64}}])
        commit([{'op': 'adjust.apply', 'target_id': ids[0], 'args': {'kind': 'levels', 'in_white': 64}}])
    reply, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
    asset, total = reply['result']['asset_id'], reply['result']['size']
    got = 0
    with open(out, 'wb') as f:
        while got < total:
            _, data = w.call('asset.read', {'asset_id': asset, 'offset': got, 'length': 16 << 20})
            f.write(data)
            got += len(data)
    w.close()
    print(f'{out}: {size}x{size} {count} layers {"16" if deep else "8"}-bit, {total / 2**20:.1f} MiB')


if __name__ == '__main__':
    main()
