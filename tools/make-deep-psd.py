#!/usr/bin/env python3 -I
# Writes a 16-bit PSD with real low bytes for large-file measurements, using the worker itself:
#   tools/make-deep-psd.py <editor-worker> <width> <height> <out.psd>
# Gradient + monochrome noise, converted to 16 bits, then a Levels pair so the low bytes differ from the high bytes.
import importlib.util
import os
import sys

spec = importlib.util.spec_from_file_location('measure_open', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'measure-open.py'))
measure_open = importlib.util.module_from_spec(spec)
spec.loader.exec_module(measure_open)


def main():
    if len(sys.argv) != 5:
        raise SystemExit('usage: make-deep-psd.py <editor-worker> <width> <height> <out.psd>')
    worker, width, height, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
    w = measure_open.Worker(worker)
    w.call('session.handshake', {'client': 'make-deep-psd', 'protocol_versions': ['1.0']})
    reply, _ = w.call('document.create', {'name': 'deep', 'width': width, 'height': height})
    doc = reply['result']['document_id']
    layer = reply['result']['nodes'][0]['id']
    rev = reply['result']['revision']

    def commit(ops):
        nonlocal rev
        tx = {'schema_version': '1.0', 'transaction_id': f'tx{rev}', 'document_id': doc, 'expected_revision': rev, 'origin': 'human',
              'label': 'make', 'policy': {'principal': 'user', 'scopes': ['document:write'], 'approved': True}, 'operations': ops}
        r, _ = w.call('edit.commit', {'document_id': doc, 'transaction': tx})
        rev = r['result']['revision']

    commit([{'op': 'gradient.apply', 'target_id': layer,
             'args': {'kind': 'linear', 'x0': 0, 'y0': 0, 'x1': width, 'y1': height, 'from': [20, 40, 90, 255], 'to': [250, 200, 120, 255], 'opacity': 1}}])
    commit([{'op': 'filter.apply', 'target_id': layer, 'args': {'kind': 'add_noise', 'amount': 0.08, 'monochromatic': True, 'seed': 7}}])
    commit([{'op': 'image.mode', 'target_id': '', 'args': {'depth': 16}}])
    commit([{'op': 'adjust.apply', 'target_id': layer, 'args': {'kind': 'levels', 'out_white': 64}}])
    commit([{'op': 'adjust.apply', 'target_id': layer, 'args': {'kind': 'levels', 'in_white': 64}}])
    reply, _ = w.call('document.export', {'document_id': doc, 'format': 'psd'})
    asset, size = reply['result']['asset_id'], reply['result']['size']
    got = 0
    with open(out, 'wb') as f:
        while got < size:
            _, data = w.call('asset.read', {'asset_id': asset, 'offset': got, 'length': 16 << 20})
            f.write(data)
            got += len(data)
    w.close()
    print(f'{out}: {width}x{height} 16-bit, {size / 2**20:.1f} MiB')


if __name__ == '__main__':
    main()
