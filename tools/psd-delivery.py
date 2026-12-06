#!/usr/bin/env python3
import argparse
import hashlib
import importlib.util
import io
import json
import logging
import platform
import signal
import sys
import time
from collections import Counter
from pathlib import Path

import numpy as np
import PIL
import psd_tools
from psd_tools import PSDImage
from psd_tools.constants import BlendMode, Tag

ROOT = Path(__file__).resolve().parent.parent
EXPECTED = ROOT / 'native' / 'tests' / 'fixtures' / 'psd-delivery-expected.json'
TOLERANCE = 3
TIMEOUT = 300
DISSOLVE_BLOCK = 8
DISSOLVE_BLOCK_Z = 4.0
DISSOLVE_GLOBAL_Z = 3.5
TASKS = {
    'T05': 'shape edges and layer classification',
    'T06': 'clipping, adjustment and group transparency compositing',
    'T07': 'type and smart filter re-render',
    'T08': 'bit depth and colour of the output',
    'T14': 'CMYK and prepress',
    'T22': 'long-tail modes and formats',
    'triage': 'not yet assigned',
}


def load_oracle():
    spec = importlib.util.spec_from_file_location('psd_oracle', ROOT / 'tools' / 'psd-oracle.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


oracle = load_oracle()


def readers():
    return {'psd_tools': psd_tools.__version__, 'Pillow': PIL.__version__, 'numpy': np.__version__,
            'python': '.'.join(platform.python_version_tuple()[:2])}


def kinds(group):
    return [[str(layer.kind), kinds(layer) if layer.is_group() else []] for layer in group]


def objects(group):
    found = Counter()
    for layer in group.descendants():
        kind = str(layer.kind)
        if kind not in ('pixel', 'group', 'psdimage'):
            found[kind] += 1
    return dict(sorted(found.items()))


def names(group):
    return [layer.name for layer in group.descendants()]


def header(psd):
    return {'version': 'PSB' if psd.version == 2 else 'PSD', 'mode': psd.color_mode.name, 'depth': psd.depth,
            'width': psd.width, 'height': psd.height}


def preview(psd):
    if not psd.has_preview():
        return None, 'no embedded preview'
    try:
        image = psd.topil()
    except Exception as e:
        return None, f'reader failure: {type(e).__name__}: {e}'
    if image is None:
        return None, 'reader failure: psd-tools cannot decode the merged image'
    return (np.asarray(image.convert('RGBA')), 'A' in image.getbands()), None


def delta(reference, ours):
    arr, with_alpha = reference
    if arr.shape != ours.shape:
        return {'missing': f'size differs: {ours.shape[1]}x{ours.shape[0]} vs {arr.shape[1]}x{arr.shape[0]}'}
    diff = np.abs(oracle.on_white(ours) - oracle.on_white(arr)).max(axis=2)
    if with_alpha:
        diff = np.maximum(diff, np.abs(ours[..., 3].astype(np.int32) - arr[..., 3].astype(np.int32)))
    return {'max': int(diff.max()), 'over': int((diff > TOLERANCE).sum()), 'pixels': int(diff.size), 'alpha': with_alpha}


def has_dissolve(source):
    return source is not None and any(layer.blend_mode == BlendMode.DISSOLVE and layer.is_visible()
                                      for layer in source.descendants())


def dissolve_density(reference, ours):
    arr, _ = reference
    if arr.shape != ours.shape:
        return None
    a = oracle.on_white(ours).astype(np.float64)
    b = oracle.on_white(arr).astype(np.float64)
    n = DISSOLVE_BLOCK
    h, w = a.shape[0] // n * n, a.shape[1] // n * n
    blocks = [x[:h, :w].reshape(h // n, n, w // n, n, -1) for x in (a, b)]
    se = np.sqrt((blocks[0].var(axis=(1, 3)) + blocks[1].var(axis=(1, 3))) / (n * n))
    block_z = np.abs(blocks[0].mean(axis=(1, 3)) - blocks[1].mean(axis=(1, 3))) / np.maximum(se, 1.0)
    count = a.shape[0] * a.shape[1]
    spread = np.sqrt((a.var(axis=(0, 1)) + b.var(axis=(0, 1))) / count)
    global_z = np.abs(a.mean(axis=(0, 1)) - b.mean(axis=(0, 1))) / np.maximum(spread, 1e-9)
    return {'block_z': round(float(block_z.max()), 2), 'global_z': round(float(global_z.max()), 2)}


def dissolve_record(session, data, name, reference, ours):
    out = dissolve_density(reference, ours) or {'missing': 'size differs'}
    asset = session.worker.upload(data, name)
    try:
        again = session.call('document.open', {'asset_id': asset})[0]
    finally:
        session.call('asset.release', {'asset_id': asset})
    try:
        out['repeat'] = bool(np.array_equal(ours, session.worker.composite(again['document_id'], again['width'], again['height'])))
    finally:
        session.call('document.close', {'document_id': again['document_id']})
    return out


def verdict(measure):
    if measure is None:
        return None
    if 'missing' in measure:
        return 'missing: ' + measure['missing']
    return 'pass' if measure['max'] <= TOLERANCE else 'fail'


def counts(report):
    return [len(report.get('lost', [])), len(report.get('degraded', []))]


class Session:
    def __init__(self, worker):
        self.worker = worker

    def call(self, method, payload, binary=b''):
        return self.worker.call(method, payload, binary)

    def commit(self, doc, revision, ops, tag):
        tx = {'transaction_id': f'{tag}-{doc}-{revision}', 'expected_revision': revision, 'origin': 'human',
              'policy': {'scopes': ['document:write']}, 'operations': ops}
        return self.call('edit.commit', {'document_id': doc, 'transaction': tx})[0]['revision']

    def export(self, doc, fmt):
        result = self.call('document.export', {'document_id': doc, 'format': fmt})[0]
        try:
            data = bytearray()
            for at in range(0, result['size'], 8 << 20):
                n = min(8 << 20, result['size'] - at)
                data += self.call('asset.read', {'asset_id': result['asset_id'], 'offset': at, 'length': n})[1]
            return bytes(data), result.get('export_report', {})
        finally:
            self.call('asset.release', {'asset_id': result['asset_id']})


def saved_record(session, doc, fmt, source, reference, source_tree, source_objects, rename=None):
    try:
        blob, report = session.export(doc, fmt)
    except RuntimeError as e:
        return {'status': 'missing', 'reason': f'export failed: {e}'}
    record = {'sha256': hashlib.sha256(blob).hexdigest(), 'bytes': len(blob), 'export': counts(report)}
    try:
        out = PSDImage.open(io.BytesIO(blob))
    except Exception as e:
        record.update(status='fail', reason=f'output unreadable: {type(e).__name__}: {e}')
        return record
    record['status'] = 'ok'
    record['header_kept'] = header(out) == header(source)
    record['tree_equal'] = kinds(out) == source_tree
    record['objects'] = objects(out)
    record['objects_kept'] = record['objects'] == source_objects
    if rename is not None:
        record['name_found'] = rename in names(out)
    if not record['tree_equal']:
        record['tree'] = kinds(out)
    if reference is None:
        return record
    ours, why = preview(out)
    record['preview'] = {'missing': 'output has ' + why} if ours is None else delta(reference, ours[0])
    return record


def rerender_plans(nodes):
    return {
        'text': [[{'op': 'text.update', 'target_id': n['id'], 'args': {'text': n['text']}}]
                 for n in nodes if n.get('kind') == 'text' and n.get('text')],
        'fill': [[{'op': 'fill_layer.update', 'target_id': n['id'], 'args': {'fill': n['fill_layer']}}]
                 for n in nodes if n.get('fill_layer')],
        'smart_filter': [[{'op': 'layer.smart.filter.set', 'target_id': n['id'], 'args': {'index': i, 'args': f['args']}}
                          for i, f in enumerate(n['smart']['filters']) if f.get('enabled')]
                         for n in nodes if n.get('smart') and any(f.get('enabled') for f in n['smart']['filters'])],
    }


def rerender(session, data, name, nodes, reference):
    out = {}
    for kind, plan in rerender_plans(nodes).items():
        if not plan:
            continue
        if reference is None:
            out[kind] = {'layers': len(plan), 'missing': 'no reference preview'}
            continue
        asset = session.worker.upload(data, name)
        try:
            opened = session.call('document.open', {'asset_id': asset})[0]
        finally:
            session.call('asset.release', {'asset_id': asset})
        doc, revision = opened['document_id'], opened['revision']
        try:
            for ops in rerender_plans(opened['nodes'])[kind]:
                revision = session.commit(doc, revision, ops, f'rerender-{kind}')
            out[kind] = {'layers': len(plan), **delta(reference, session.worker.composite(doc, opened['width'], opened['height']))}
        except RuntimeError as e:
            out[kind] = {'layers': len(plan), 'missing': f're-render refused: {e}'}
        finally:
            session.call('document.close', {'document_id': doc})
    return out


def measure(session, path, data):
    record = {'bytes': len(data)}
    try:
        source = PSDImage.open(io.BytesIO(data))
        record['header'] = header(source)
        reference, why = preview(source)
        source_tree = kinds(source)
        source_objects = objects(source)
    except Exception as e:
        source, reference, why = None, None, f'reader failure: {type(e).__name__}: {e}'
        source_tree, source_objects = None, None
    record['reference'] = why or 'embedded preview'
    asset = session.worker.upload(data, path.name)
    try:
        try:
            opened = session.call('document.open', {'asset_id': asset})[0]
        except RuntimeError as e:
            record['open'] = {'status': 'refused', 'reason': f'import refused: {e}'}
            return record
    finally:
        session.call('asset.release', {'asset_id': asset})
    doc = opened['document_id']
    report = opened.get('import_report', {})
    record['open'] = {'status': 'ok', 'import': counts(report)}
    record['degradation'] = {'lost': report.get('lost', []), 'degraded': report.get('degraded', [])}
    try:
        w, h = opened['width'], opened['height']
        if reference is not None:
            ours = session.worker.composite(doc, w, h)
            record['preview_open'] = delta(reference, ours)
            if has_dissolve(source):
                record['dissolve'] = dissolve_record(session, data, path.name, reference, ours)
        if source is None:
            record['saved'] = record['renamed'] = {'status': 'missing', 'reason': record['reference']}
            return record
        fmt = 'psb' if path.suffix.lower() == '.psb' else 'psd'
        revision = opened['revision']
        record['saved'] = saved_record(session, doc, fmt, source, reference, source_tree, source_objects)
        target = next((n for n in opened['nodes'] if n.get('kind') == 'raster'), None) or next(iter(opened['nodes']), None)
        if target is None:
            record['renamed'] = {'status': 'missing', 'reason': 'no layer to rename'}
        else:
            name = 'delivery-rename-control'
            try:
                revision = session.commit(doc, revision, [{'op': 'layer.rename', 'target_id': target['id'], 'args': {'name': name}}], 'rename')
                record['renamed'] = saved_record(session, doc, fmt, source, reference, source_tree, source_objects, name)
            except RuntimeError as e:
                record['renamed'] = {'status': 'missing', 'reason': f'rename refused: {e}'}
        record['rerender'] = rerender(session, data, path.name, opened['nodes'], reference)
        return record
    finally:
        session.call('document.close', {'document_id': doc})


def checks(record):
    out = {}
    if record['open']['status'] != 'ok':
        out['open'] = 'fail'
        return out
    out['open'] = 'pass'
    out['preview.open'] = verdict(record.get('preview_open')) or 'missing: ' + record['reference']
    d = record.get('dissolve')
    if d is not None:
        out['dissolve.repeat'] = 'pass' if d['repeat'] else 'fail'
        out['dissolve.density'] = ('missing: ' + d['missing'] if 'missing' in d else
                                   'pass' if d['block_z'] <= DISSOLVE_BLOCK_Z and d['global_z'] <= DISSOLVE_GLOBAL_Z else 'fail')
    for kind, r in record.get('rerender', {}).items():
        out['rerender.' + kind] = verdict(r)
    for key in ('saved', 'renamed'):
        r = record.get(key)
        if r is None:
            continue
        if r['status'] == 'missing':
            out['save.' + key] = 'missing: ' + r['reason']
            continue
        if r['status'] != 'ok':
            out['save.' + key] = 'fail'
            continue
        out['save.' + key] = 'pass' if r['header_kept'] and r.get('name_found', True) else 'fail'
        out['preview.' + key] = verdict(r.get('preview')) or 'missing: ' + record['reference']
        if key == 'saved':
            out['tree'] = 'pass' if r['tree_equal'] else 'fail'
            out['editable'] = 'pass' if r['objects_kept'] else 'fail'
    return out


def degradation(record):
    out = {'import': record['open'].get('import')}
    if record.get('saved', {}).get('export') is not None:
        out['export'] = record['saved']['export']
    return out


class Timeout(Exception):
    pass


def alarm(signum, frame):
    raise Timeout()


def run(args, names_):
    worker = oracle.Worker(args.worker)
    session = Session(worker)
    signal.signal(signal.SIGALRM, alarm)
    results = {}
    for name in names_:
        path = args.corpus / name
        data = path.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        started = time.monotonic()
        signal.alarm(TIMEOUT)
        try:
            record = measure(session, path, data)
        except Timeout:
            record = {'open': {'status': 'timeout', 'reason': f'no answer within {TIMEOUT} s'}}
            worker.restart()
        except oracle.WorkerDied as e:
            record = {'open': {'status': 'crash', 'reason': str(e)}}
            worker.restart()
        except Exception as e:
            record = {'open': {'status': 'error', 'reason': f'{type(e).__name__}: {e}'}}
        finally:
            signal.alarm(0)
        record['file'] = name
        record['sha256'] = digest
        record['seconds'] = round(time.monotonic() - started, 3)
        record['checks'] = checks(record)
        results[digest] = record
        if args.verbose:
            print(f'{name:48} {record["seconds"]:7.2f} s  ' + ' '.join(f'{k}={v.split(":")[0]}' for k, v in record['checks'].items()))
    worker.proc.stdin.close()
    worker.proc.wait()
    return results


def compare(expected, results):
    problems = []
    known = Counter()
    missing = Counter()
    verified = 0
    for digest, record in results.items():
        name = record['file']
        entry = expected['files'].get(digest)
        if entry is None:
            problems.append(f'{name}: not in {EXPECTED.name} (new input; record it with --record)')
            continue
        want = entry['checks']
        for check, got in record['checks'].items():
            exp = want.get(check)
            if exp is None:
                problems.append(f'{name}: {check} = {got} has no expected result (record it with --record)')
            elif exp == 'pass' and got != 'pass':
                problems.append(f'{name}: REGRESSION {check}: verified pass, now {got}{detail(record, check)}')
            elif exp == 'fail' and got == 'pass':
                problems.append(f'{name}: {check} now passes (known failure, {entry["known"][check]["task"]}); '
                                'record the win with --record so it becomes must-pass')
            elif exp == 'fail' and got == 'fail':
                known[entry['known'][check]['task']] += 1
                worst = entry['known'][check].get('max')
                now = measured(record, check)
                if worst is not None and now is not None and now['max'] > worst:
                    problems.append(f'{name}: REGRESSION {check}: known failure got worse, max {worst} -> {now["max"]}'
                                    f'{detail(record, check)}')
            elif exp.startswith('missing') and got != exp:
                problems.append(f'{name}: {check} was "{exp}", now "{got}"; record it with --record')
            elif exp.startswith('missing'):
                missing[exp.split(':', 2)[1].strip()] += 1
            elif exp == 'pass':
                verified += 1
        for check in want:
            if check not in record['checks']:
                problems.append(f'{name}: {check} expected "{want[check]}" but was not measured')
        if entry.get('degradation') != degradation(record):
            problems.append(f'{name}: degradation counts {degradation(record)} differ from the recorded '
                            f'{entry.get("degradation")}; more is a regression, fewer must be recorded with --record')
    return problems, known, missing, verified


def measured(record, check):
    r = {'preview.open': record.get('preview_open'), 'preview.saved': record.get('saved', {}).get('preview'),
         'preview.renamed': record.get('renamed', {}).get('preview')}.get(check)
    if check.startswith('rerender.'):
        r = record.get('rerender', {}).get(check.split('.', 1)[1])
    return r if r and 'max' in r else None


def detail(record, check):
    r = measured(record, check)
    if r:
        return f' (max {r["max"]}, {r["over"]} of {r["pixels"]} pixels over {TOLERANCE})'
    return ''


def classify(record, check, source):
    present = set()
    effects = False
    if source is not None:
        for layer in source.descendants():
            present.add(str(layer.kind))
            if layer.tagged_blocks is not None and layer.tagged_blocks.get_data(Tag.KNOCKOUT_SETTING):
                present.add('knockout')
            if getattr(layer, 'clipping', False):
                present.add('clipping')
            effects = effects or bool(getattr(layer, 'effects', None))
    mode = record.get('header', {}).get('mode', '')
    depth = record.get('header', {}).get('depth', 8)
    if check == 'open':
        reason = record['open'].get('reason', record['open']['status'])
        return reason, 'T14' if 'CMYK' in reason else 'T22'
    if check in ('save.saved', 'save.renamed'):
        r = record.get('saved' if check == 'save.saved' else 'renamed', {})
        if r.get('status') == 'ok' and not r.get('header_kept'):
            return f'output header differs from the input ({mode}, {depth} bit)', 'T08'
        if r.get('status') == 'ok' and r.get('name_found') is False and mode in ('BITMAP', 'INDEXED'):
            return f'{mode.title()} files are saved without layer records, so the renamed layer is not in the output', 'T22'
        if r.get('status') == 'ok' and r.get('name_found') is False:
            return 'the renamed layer is not in the output', 'triage'
        return r.get('reason', 'save failed'), 'triage'
    if check in ('tree', 'editable'):
        if source is not None and not list(source):
            return 'the input has no layer records; the saved file adds a pixel layer', 'T05'
        if 'shape' in present:
            return 'shape layers change kind on save', 'T05'
        if 'type' in present or 'smartobject' in present:
            return 'type or smart object layers change kind on save', 'T07'
        return 'layer kinds change on save', 'T05'
    if check.startswith('rerender.'):
        return f'{check.split(".", 1)[1]} re-render differs from the stored pixels', 'T07'
    if check.startswith('dissolve.'):
        return 'Dissolve is not repeatable or its local density differs from the merged image', 'T05'
    if 'knockout' in present:
        return 'shallow and deep knockout are not composited', 'T06'
    if 'clipping' in present or any(k in present for k in ADJUSTMENTS) or 'group' in present:
        return 'clipping, adjustment or group compositing differs from the merged image', 'T06'
    if 'shape' in present:
        return 'shape edges differ from the merged image', 'T05'
    if 'type' in present or 'smartobject' in present:
        return 'type or smart object pixels differ from the merged image', 'T07'
    if effects:
        return 'layer effects differ from the merged image', 'triage'
    if mode not in ('RGB', 'GRAYSCALE') or depth != 8:
        return f'{mode} {depth}-bit composite differs from the merged image', 'T08'
    return f'{mode.title()} composite differs from the merged image', 'triage'


ADJUSTMENTS = {'brightnesscontrast', 'levels', 'curves', 'exposure', 'vibrance', 'huesaturation', 'colorbalance',
               'blackandwhite', 'photofilter', 'channelmixer', 'colorlookup', 'invert', 'posterize', 'threshold',
               'selectivecolor', 'gradientmap', 'solidcolorfill', 'gradientfill', 'patternfill'}


def record_expected(args, expected, results):
    files = dict(expected.get('files', {}))
    for digest, record in results.items():
        old = files.get(digest, {})
        known = {}
        source = None
        for check, got in record['checks'].items():
            if got != 'fail':
                continue
            now = measured(record, check)
            if check in old.get('known', {}) and old.get('checks', {}).get(check) == 'fail':
                known[check] = {**old['known'][check], **({'max': now['max']} if now else {})}
                continue
            if source is None:
                try:
                    source = PSDImage.open(args.corpus / record['file'])
                except Exception:
                    source = False
            reason, task = classify(record, check, source or None)
            known[check] = {'reason': reason, 'task': task, **({'max': now['max']} if now else {})}
        entry = {'file': record['file'], 'checks': record['checks']}
        if known:
            entry['known'] = known
        entry['degradation'] = degradation(record)
        files[digest] = entry
    out = {'schema': 1, 'corpus': 'tools/psd-corpus.sha256', 'tolerance': TOLERANCE, 'readers': readers(),
           'tasks': TASKS, 'files': dict(sorted(files.items(), key=lambda kv: kv[1]['file']))}
    args.expected.write_text(json.dumps(out, indent=1, ensure_ascii=False) + '\n')


def summary(results, known, missing, verified, problems, seconds):
    total = Counter()
    for record in results.values():
        for check, got in record['checks'].items():
            total[got.split(':')[0]] += 1
    print(f'psd delivery: {len(results)} files, '
          f'{seconds:.0f} s; checks pass {total["pass"]}, fail {total["fail"]}, missing {total["missing"]}; '
          f'verified {verified}, regressions {sum(1 for p in problems if "REGRESSION" in p)}, other changes '
          f'{sum(1 for p in problems if "REGRESSION" not in p)}')
    print('psd delivery: known failures by task: ' + (', '.join(f'{t} {n}' for t, n in sorted(known.items())) or 'none'))
    print('psd delivery: missing by reason: ' + (', '.join(f'{r} {n}' for r, n in missing.most_common()) or 'none'))


def main():
    ap = argparse.ArgumentParser(description='Per-file delivery gate for the PSD corpus pinned by tools/psd-corpus.sha256: '
                                 'for every file it records open, the open preview, the as-is and renamed-layer saves '
                                 'read back by psd-tools (preview, ordered layer type tree, header, editable object kinds), '
                                 'degradation counts and forced re-render of text, fill and smart filter layers, and '
                                 'compares each check with the expected results keyed by input SHA-256 '
                                 '(native/tests/fixtures/psd-delivery-expected.json, docs/native.md 6.104).')
    ap.add_argument('worker')
    ap.add_argument('--corpus', type=Path, default=oracle.DEFAULT_CORPUS)
    ap.add_argument('--expected', type=Path, default=EXPECTED)
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--json', type=Path, help='write every per-file record here')
    ap.add_argument('--record', action='store_true', help='write the current results as the expected results')
    ap.add_argument('--verbose', action='store_true')
    args = ap.parse_args()
    logging.disable(logging.CRITICAL)
    pinned, problems = oracle.check_pin(args.corpus)
    if problems:
        print(f'psd delivery: {args.corpus} does not match {oracle.PIN.name}:')
        for p in problems[:20]:
            print(f'  {p}')
        sys.exit(1)
    selected = [n for n in pinned if not args.only or n in args.only]
    expected = json.loads(args.expected.read_text()) if args.expected.is_file() else {'files': {}}
    if expected.get('readers') and expected['readers'] != readers() and not args.record:
        print(f'psd delivery: reader versions {readers()} differ from the recorded {expected["readers"]}; '
              'the results are only comparable with the pinned readers')
        sys.exit(1)
    started = time.monotonic()
    results = run(args, selected)
    seconds = time.monotonic() - started
    if args.json:
        args.json.write_text(json.dumps(results, indent=1, ensure_ascii=False, sort_keys=True))
    if args.record:
        record_expected(args, expected, results)
        print(f'psd delivery: recorded {len(results)} files in {args.expected}')
        return
    problems, known, missing, verified = compare(expected, results)
    if not args.only:
        absent = set(expected['files']) - set(results)
        problems += [f'{expected["files"][d]["file"]}: expected but not in the corpus run' for d in sorted(absent)]
    for p in problems:
        print(f'  {p}')
    summary(results, known, missing, verified, problems, seconds)
    sys.exit(1 if problems else 0)


if __name__ == '__main__':
    main()
